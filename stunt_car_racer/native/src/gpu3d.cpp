// gpu3d.cpp — voir gpu3d.hpp
#include "gpu3d.hpp"
#include "lang.hpp"

#include <SDL.h>
#ifdef __EMSCRIPTEN__
// navigateur : WebGL2 (OpenGL ES 3.0) dans un canevas caché à part, à côté de celui du jeu
#include <GLES3/gl3.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#ifndef APIENTRY
#define APIENTRY
#endif
#else
#include <SDL_opengl.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace scr {

namespace {
// fonctions OpenGL au-delà de la version 1.1, chargées à l'exécution
#ifdef __EMSCRIPTEN__
#define GLF(ret, name, args) auto *const p_##name = &name;   // fonctions WebGL liées directement
#else
#define GLF(ret, name, args) typedef ret(APIENTRY *name##_t) args; name##_t p_##name = nullptr;
#endif
GLF(GLuint, glCreateShader, (GLenum))
GLF(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *))
GLF(void, glCompileShader, (GLuint))
GLF(void, glGetShaderiv, (GLuint, GLenum, GLint *))
GLF(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))
GLF(GLuint, glCreateProgram, ())
GLF(void, glAttachShader, (GLuint, GLuint))
GLF(void, glLinkProgram, (GLuint))
GLF(void, glGetProgramiv, (GLuint, GLenum, GLint *))
GLF(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))
GLF(void, glDeleteShader, (GLuint))
GLF(void, glUseProgram, (GLuint))
GLF(GLint, glGetUniformLocation, (GLuint, const GLchar *))
GLF(void, glUniform1i, (GLint, GLint))
GLF(void, glUniform1f, (GLint, GLfloat))
GLF(void, glUniform2f, (GLint, GLfloat, GLfloat))
GLF(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))
GLF(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))
GLF(void, glUniform4fv, (GLint, GLsizei, const GLfloat *))
GLF(void, glUniformMatrix3fv, (GLint, GLsizei, GLboolean, const GLfloat *))
GLF(void, glGenVertexArrays, (GLsizei, GLuint *))
GLF(void, glBindVertexArray, (GLuint))
GLF(void, glGenBuffers, (GLsizei, GLuint *))
GLF(void, glBindBuffer, (GLenum, GLuint))
GLF(void, glBufferData, (GLenum, ptrdiff_t, const void *, GLenum))
GLF(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))
GLF(void, glEnableVertexAttribArray, (GLuint))
GLF(void, glGenFramebuffers, (GLsizei, GLuint *))
GLF(void, glBindFramebuffer, (GLenum, GLuint))
GLF(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))
GLF(void, glGenRenderbuffers, (GLsizei, GLuint *))
GLF(void, glBindRenderbuffer, (GLenum, GLuint))
GLF(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))
GLF(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))
GLF(void, glRenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))
GLF(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))
GLF(GLenum, glCheckFramebufferStatus, (GLenum))
GLF(void, glActiveTexture, (GLenum))
GLF(void, glDrawBuffers, (GLsizei, const GLenum *))
GLF(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))
GLF(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei))
#undef GLF

bool loadGl() {
#ifdef __EMSCRIPTEN__
  return true;
#else
  bool ok = true;
#define L(name) ok = ok && (p_##name = reinterpret_cast<name##_t>(SDL_GL_GetProcAddress(#name))) != nullptr;
  L(glCreateShader) L(glShaderSource) L(glCompileShader) L(glGetShaderiv) L(glGetShaderInfoLog) L(glCreateProgram)
  L(glAttachShader) L(glLinkProgram) L(glGetProgramiv) L(glGetProgramInfoLog) L(glDeleteShader) L(glUseProgram)
  L(glGetUniformLocation) L(glUniform1i) L(glUniform1f) L(glUniform2f) L(glUniform3f) L(glUniform4f) L(glUniform4fv) L(glUniformMatrix3fv)
  L(glGenVertexArrays) L(glBindVertexArray) L(glGenBuffers) L(glBindBuffer) L(glBufferData) L(glVertexAttribPointer)
  L(glEnableVertexAttribArray) L(glGenFramebuffers) L(glBindFramebuffer) L(glFramebufferTexture2D) L(glGenRenderbuffers)
  L(glBindRenderbuffer) L(glRenderbufferStorage) L(glFramebufferRenderbuffer) L(glCheckFramebufferStatus) L(glActiveTexture) L(glDrawBuffers) L(glBlendFuncSeparate) L(glDrawArraysInstanced) L(glRenderbufferStorageMultisample) L(glBlitFramebuffer)
#undef L
  return ok;
#endif
}

constexpr GLenum K_ARRAY = 0x8892, K_ELEMENT = 0x8893, K_STREAM = 0x88E0, K_FRAG = 0x8B30, K_VERT = 0x8B31,
                 K_COMPILE = 0x8B81, K_LINK = 0x8B82, K_FB = 0x8D40, K_RB = 0x8D41, K_COLOR0 = 0x8CE0, K_DEPTH_ATT = 0x8D00,
                 K_DEPTH24 = 0x81A6, K_FB_OK = 0x8CD5, K_TEX0 = 0x84C0, K_R32F = 0x822E, K_RED = 0x1903, K_RGBA8 = 0x8058,
                 K_BGRA = 0x80E1, K_REV = 0x8367, K_LOD_MAX = 0x813B, K_LOD_BASE = 0x813C, K_LEVEL_MAX = 0x813D;

// ------------------------------------------------------------------ programmes
const char *VS_POLY = R"(#version 330 core
layout(location = 0) in vec3 aCam;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec3 aMisc;     // profondeur fixée (-1 : non), alpha, texture (-1 : aucune)
layout(location = 3) in vec3 aO;
layout(location = 4) in vec3 aU;
layout(location = 5) in vec3 aV;
layout(location = 6) in vec4 aSW;       // s0 s1 w0 w1
layout(location = 7) in vec3 aR;        // rayon, flou, netteté
layout(location = 8) in vec3 aN;        // normale du plan (monde)
uniform vec4 uProj;   // focale x, focale y, centre x, centre y (pixels)
uniform vec2 uSize;
uniform mat3 uMt;     // repère caméra -> monde (rotation)
out vec3 vRel;        // point du monde relatif à la caméra
flat out vec4 vColor; flat out vec3 vMisc, vO, vU, vV, vR, vN; flat out vec4 vSW;
void main() {
  float z = aCam.z;
  vec2 s = vec2(uProj.z + uProj.x * aCam.x / z, uProj.w - uProj.y * aCam.y / z);
  gl_Position = vec4((s / uSize * 2.0 - 1.0) * z, 0.0, z);
  vRel = uMt * aCam;
  vColor = aColor; vMisc = aMisc; vO = aO; vU = aU; vV = aV; vSW = aSW; vR = aR; vN = aN;
}
)";

// herbe : un brin effilé et courbé (7 niveaux, bande de triangles), répété par instances sur une grille
// qui suit la caméra ; position, taille, orientation et couleur tirées du numéro de case du monde
// (stables quand on avance), masque des zones sans herbe (route, rampes, décor), vent calculé ici
const char *VS_GRASS = R"(#version 330 core
layout(location = 0) in vec2 aBlade;   // hauteur relative (0 : pied, 1 : pointe), côté (-1 / 1)
uniform vec4 uProj;
uniform vec2 uSize;
uniform mat3 uMt;
uniform vec3 uCamPos;
uniform sampler2D uMask;
uniform vec4 uBox;       // coin (x, z) et taille du masque
uniform float uGround, uTime, uWind, uSpacing, uRadius, uSnowV;
uniform int uN;
out vec3 vRel;
out vec3 vNrm;
out float vT;
out vec3 vTint;
float h1(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
  vRel = vec3(0.0); vNrm = vec3(0.0, 1.0, 0.0); vT = 0.0; vTint = vec3(1.0);
  int cx = gl_InstanceID % uN, cz = gl_InstanceID / uN;
  vec2 cell = floor(uCamPos.xz / uSpacing) + vec2(float(cx - uN / 2), float(cz - uN / 2));
  float r1 = h1(cell), r2 = h1(cell + 17.31), r3 = h1(cell + 41.77), r4 = h1(cell + 73.13);
  vec2 p = (cell + vec2(r1, r2)) * uSpacing;
  vec2 rel = p - uCamPos.xz;
  float d = length(rel);
  vec2 muv = (p - uBox.xy) / uBox.zw;
  float m = (muv.x < 0.0 || muv.y < 0.0 || muv.x > 1.0 || muv.y > 1.0) ? 1.0 : textureLod(uMask, muv, 0.0).r;
  float dens = m * (1.0 - smoothstep(uRadius * 0.4, uRadius, d));   // au loin : de moins en moins de brins
  vec3 fwd = uMt * vec3(0.0, 0.0, 1.0);
  if (dens <= r4 || d < 110.0 || r2 < 0.75 * uSnowV ||   // neige : les trois quarts des brins enfouis
       dot(vec3(rel.x, uGround - uCamPos.y, rel.y), fwd) < -300.0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
  float grow = clamp((dens - r4) / 0.25, 0.0, 1.0);   // pousse en douceur à l'entrée de la zone
  float H = (16.0 + 30.0 * r3 * r3) * (0.6 + 0.4 * m) * grow * smoothstep(110.0, 260.0, d) * (1.0 - 0.55 * uSnowV);   // couchée sous la voiture, à moitié enfouie sous la neige
  float ang = r1 * 6.2831853 + r2 * 2.0;
  vec2 dir = vec2(cos(ang), sin(ang)), side = vec2(-dir.y, dir.x);
  float t = aBlade.x;
  float w = (1.3 + 1.0 * r2) * pow(1.0 - t, 0.8) * (1.0 + 3.0 * d / uRadius);   // plus large au loin : pas de scintillement
  vec2 wd = vec2(0.8, 0.6);
  float gust = 0.5 + 0.5 * sin(uTime * 1.1 + dot(p, wd) * 0.0021) * sin(uTime * 0.37 + dot(p, wd.yx) * 0.0013);
  float sway = sin(uTime * 2.6 + r1 * 6.2831 + dot(p, wd) * 0.012) * 0.3;
  float bendAmt = 0.25 + 0.45 * r3 + (gust * 0.6 + sway) * (0.35 + 0.9 * uWind);
  vec2 bd = normalize(mix(dir, wd, 0.55 + 0.3 * gust));
  float bend = bendAmt * t * t;
  vec3 wp = vec3(p.x, uGround, p.y) + vec3(side.x, 0.0, side.y) * w * aBlade.y;
  wp.xz += bd * bend * H * 0.75;
  wp.y += H * t * (1.0 - 0.3 * bendAmt * bendAmt * t);
  vNrm = normalize(vec3(dir.x, 0.0, dir.y) * (1.0 - 0.5 * t) + vec3(bd.x, 1.6, bd.y) * 0.5 * t);   // normale qui suit la courbure
  vT = t;
  vTint = mix(vec3(0.85, 0.95, 0.7), vec3(1.1, 1.05, 0.75), r2) * (0.85 + 0.3 * r4);
  vRel = wp - uCamPos;
  vec3 a = transpose(uMt) * vRel;
  float z = a.z;
  vec2 s = vec2(uProj.z + uProj.x * a.x / z, uProj.w - uProj.y * a.y / z);
  gl_Position = vec4((s / uSize * 2.0 - 1.0) * z, 0.0, z);
}
)";

const char *FS_GRASS = R"(#version 330 core
in vec3 vRel;
in vec3 vNrm;
in float vT;
in vec3 vTint;
uniform vec3 uCamPos;
uniform vec3 uAmb;
uniform vec3 uSunDirP;
uniform vec4 uFog;
uniform float uFogMax;
uniform float uShadowK;
uniform int uNLights;
uniform vec4 uLights[32];
uniform float uLightK;
uniform int uShadowOn;
uniform sampler2D uShadow;
uniform mat3 uLight;
uniform vec4 uShadowBox;
uniform float uShadowDepth;
uniform float uSnow;
out vec4 oColor;
float sunShadow(vec3 w) {
  vec3 l = uLight * (w - uShadowBox.xyz);
  vec2 uv = l.xy / uShadowBox.w * 0.5 + 0.5;
  float d = l.z / uShadowDepth * 0.5 + 0.5;
  if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0 || d >= 1.0) return 0.0;
  vec2 ts = 1.0 / vec2(textureSize(uShadow, 0));
  float s = 0.0;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++)
      s += texture(uShadow, uv + vec2(float(x), float(y)) * ts * 1.5).r < d - 0.0012 ? 1.0 : 0.0;
  vec2 e = min(uv, 1.0 - uv);
  return s / 9.0 * clamp(min(e.x, e.y) * 12.0, 0.0, 1.0);
}
uniform vec3 uCloudSh;   // ombre des nuages au sol : temps du ciel, pluie, orage (0 : aucune)
float chash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float cnoise(vec3 x) {
  vec3 i = floor(x), f = fract(x);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(chash(i), chash(i + vec3(1.0, 0.0, 0.0)), f.x), mix(chash(i + vec3(0.0, 1.0, 0.0)), chash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
             mix(mix(chash(i + vec3(0.0, 0.0, 1.0)), chash(i + vec3(1.0, 0.0, 1.0)), f.x), mix(chash(i + vec3(0.0, 1.0, 1.0)), chash(i + vec3(1.0)), f.x), f.y), f.z);
}
// même couche que les nuages du ciel, vue depuis le sol dans la direction du soleil : 0 (soleil) à 1 (ombre)
float cloudShadow(vec3 w, vec3 sunDir) {
  float dist = length(w - uCamPos);
  if (uCloudSh.x <= 0.0 || sunDir.y < 0.05 || dist > 60000.0) return 0.0;   // décor lointain : coordonnées trop grandes
  vec3 sd = normalize(sunDir);
  float cov = 0.56 - 0.26 * uCloudSh.y - 0.1 * uCloudSh.z, acc = 0.0;
  for (int i = 0; i < 3; i++) {
    float y = 8300.0 + float(i) * 1400.0, h = (y - 7500.0) / 5000.0;
    vec3 p = w + sd * ((y - w.y) / sd.y);
    vec3 q = p / 3400.0 + vec3(uCloudSh.x * 0.045, 0.0, uCloudSh.x * 0.02);
    float n = cnoise(q) * 0.56 + cnoise(q * 2.03 + 11.0) * 0.27 + 0.085;
    acc += clamp((n - cov) * 5.0, 0.0, 1.0) * smoothstep(0.0, 0.12, h) * smoothstep(1.0, 0.45, h);
  }
  return (1.0 - exp(-acc * 1.6)) * (1.0 - smoothstep(30000.0, 60000.0, dist));
}
void main() {
  gl_FragDepth = clamp(-log2(max(gl_FragCoord.w, 1e-30)) / 48.0, 0.0, 1.0);
  vec3 v = normalize(vRel);
  vec3 n = normalize(vNrm);
  if (dot(n, v) > 0.0) n = -n;   // brin vu des deux côtés
  vec3 sun = normalize(uSunDirP);
  vec3 root = vec3(0.10, 0.20, 0.05), tip = vec3(0.45, 0.62, 0.20);
  vec3 alb = mix(root, tip, smoothstep(0.0, 1.0, vT)) * vTint;
  alb = mix(alb, vec3(0.88, 0.9, 0.95), uSnow * (0.6 + 0.35 * smoothstep(0.2, 1.0, vT)));   // neige : brins poudrés
  float sh = uShadowOn != 0 ? 1.0 - uShadowK * 1.6 * sunShadow(uCamPos + vRel) : 1.0;
  sh *= 1.0 - min(0.9, uShadowK * 1.9) * cloudShadow(uCamPos + vRel, uSunDirP);
  float day = clamp(uAmb.g * 1.25 - 0.1, 0.0, 1.0);
  float diff = max(dot(n, sun), 0.0);
  float trans = pow(max(dot(v, sun), 0.0), 3.0) * vT * 0.9;            // contre-jour : la lumière traverse la pointe
  float spec = pow(max(dot(reflect(v, n), sun), 0.0), 24.0) * 0.18 * vT; // reflet cireux
  float ao = mix(0.35, 1.0, vT);                                        // pied dans l'ombre des autres brins
  vec3 light = uAmb * (0.55 + 0.45 * diff * sh) * ao + vec3(1.0, 0.95, 0.75) * (trans * sh * day) + vec3(spec * sh * day);
  if (uLightK > 0.0) {
    vec3 w = uCamPos + vRel;
    for (int i = 0; i < uNLights; i++) {
      vec3 L = uLights[i].xyz - w;
      float a = clamp(1.0 - length(L) / uLights[i].w, 0.0, 1.0);
      light += vec3(1.0, 0.9, 0.72) * (a * a * 1.7 * uLightK) * ao;
    }
  }
  light = mix(light, uAmb * (0.9 + 0.2 * vT), uSnow * 0.85);   // neige : lumière diffuse, pas d'ombre au pied
  vec3 c = alb * light;
  if (uFogMax > 0.0) c = mix(c, uFog.rgb, uFogMax * (1.0 - exp(-length(vRel) / uFog.w)));
  oColor = vec4(c, 1.0);
}
)";

const char *FS_POLY = R"(#version 330 core
in vec3 vRel;
flat in vec4 vColor; flat in vec3 vMisc, vO, vU, vV, vR, vN; flat in vec4 vSW;
uniform vec3 uCamPos;
uniform float uFocal;
uniform float uTrans;      // 1 : passe des surfaces semi-transparentes
uniform vec3 uAmb;          // lumière du jour / du crépuscule / de la nuit (1 : plein jour)
uniform float uShadowK;     // force des ombres du soleil
uniform int uNLights;       // lampes allumées la nuit (projecteurs, écrans)
uniform vec4 uLights[32];   // position (monde), portée
uniform float uLightK;
uniform vec3 uFwd;          // phares : direction du regard (monde)
uniform vec3 uSunDirP;      // vers le soleil (monde) : reflets de la carrosserie
uniform float uGloss;       // carrosserie vernie (0 : mate)
uniform float uSnow;        // neige : surfaces tournées vers le ciel blanchies
uniform float uRain;        // pluie : route mouillée (assombrie, flaques), reflets calculés après coup
uniform int uShadowOn;      // ombres du soleil (carte des profondeurs vue du soleil)
uniform sampler2D uShadow;
uniform mat3 uLight;        // monde -> repère du soleil (droite, haut, direction)
uniform vec4 uShadowBox;    // centre (x, y, z), demi-côté
uniform float uShadowDepth; // demi-profondeur du volume
float sunShadow(vec3 w) {
  vec3 l = uLight * (w - uShadowBox.xyz);
  vec2 uv = l.xy / uShadowBox.w * 0.5 + 0.5;
  float d = l.z / uShadowDepth * 0.5 + 0.5;
  if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0 || d >= 1.0) return 0.0;
  vec2 ts = 1.0 / vec2(textureSize(uShadow, 0));
  float bias = 0.0009, s = 0.0;
  // ombres douces à pénombre variable (PCSS) : nettes au contact de l'objet, floues loin de lui
  // 1) recherche des obstacles autour du point : profondeur moyenne de ce qui cache le soleil
  float rot = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853;   // tourne le motif par pixel
  mat2 R = mat2(cos(rot), sin(rot), -sin(rot), cos(rot));
  float blk = 0.0, nb = 0.0;
  for (int i = 0; i < 12; i++) {
    float r = sqrt((float(i) + 0.5) / 12.0), a = float(i) * 2.3999632;   // spirale (angle d'or)
    vec2 o = R * vec2(cos(a), sin(a)) * r * ts * 24.0;
    float z = texture(uShadow, uv + o).r;
    if (z < d - bias) { blk += z; nb += 1.0; }
  }
  if (nb < 0.5) s = 0.0;
  else {
    blk /= nb;
    // 2) largeur de pénombre : distance obstacle -> sol (unités du monde) fois la taille apparente du soleil
    float dist = (d - blk) * 2.0 * uShadowDepth;
    float pen = clamp(dist * 0.035 / (2.0 * uShadowBox.w), ts.x * 0.7, ts.x * 22.0);
    for (int i = 0; i < 24; i++) {
      float r = sqrt((float(i) + 0.5) / 24.0), a = float(i) * 2.3999632;
      vec2 o = R * vec2(cos(a), sin(a)) * r * pen;
      s += texture(uShadow, uv + o).r < d - bias - pen * 0.15 ? 1.0 : 0.0;   // biais élargi avec le flou (pas d'acné)
    }
    s /= 24.0;
  }
  vec2 e = min(uv, 1.0 - uv);
  return s * clamp(min(e.x, e.y) * 12.0, 0.0, 1.0);   // fondu au bord de la carte
}
uniform vec4 uFog;         // brume (mode Ultra) : couleur, distance caractéristique ; uFogMax = 0 : aucune
uniform float uFogMax;
uniform sampler2D uTex[4]; // sol (plaques), sol (détail), route, murs
uniform float uAniso;      // 1 : filtrage anisotrope matériel disponible
out vec4 oColor;

uint hash2(int x, int y, uint seed) {
  uint h = uint(x) * 374761393u + uint(y) * 668265263u + seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
float vnoise(float x, float y, uint seed) {
  float fx = floor(x), fy = floor(y);
  int ix = int(fx), iy = int(fy);
  float tx = x - fx, ty = y - fy;
  tx = tx * tx * (3.0 - 2.0 * tx); ty = ty * ty * (3.0 - 2.0 * ty);
  float v00 = float(hash2(ix, iy, seed) & 0xffffu) / 32767.5 - 1.0, v10 = float(hash2(ix + 1, iy, seed) & 0xffffu) / 32767.5 - 1.0;
  float v01 = float(hash2(ix, iy + 1, seed) & 0xffffu) / 32767.5 - 1.0, v11 = float(hash2(ix + 1, iy + 1, seed) & 0xffffu) / 32767.5 - 1.0;
  float a = v00 + (v10 - v00) * tx, b = v01 + (v11 - v01) * tx;
  return a + (b - a) * ty;
}
float oct(float x, float y, float scale, float amp, float foot, uint seed) {
  float k = clamp(1.5 - foot / scale * 2.0, 0.0, 1.0);
  return k > 0.0 ? vnoise(x / scale, y / scale, seed) * amp * k : 0.0;
}
float mip(int t, float u, float v, float foot) {
  float l = foot > 1.0 ? ceil(log2(foot)) : 0.0;
  l = min(l, 8.0);
  vec2 uv = vec2(u, v) / 256.0;
  if (uAniso > 0.5 && t >= 2) {   // route et murs : vraies dérivées écran, filtrage anisotrope matériel (net au loin, vu en rasant)
    vec2 gx = dFdx(uv), gy = dFdy(uv);   // (pas le sol : sa répétition dessinerait un quadrillage)
    if (t == 2) return textureGrad(uTex[2], uv, gx, gy).r;
    return textureGrad(uTex[3], uv, gx, gy).r;
  }
  if (t == 0) return textureLod(uTex[0], uv, l).r;
  if (t == 1) return textureLod(uTex[1], uv, l).r;
  if (t == 2) return textureLod(uTex[2], uv, l).r;
  return textureLod(uTex[3], uv, l).r;
}
vec3 rgb(uint c) { return vec3(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u)) / 255.0; }
float blurSin(float a, float n, float d) { float nd = n * d; return abs(nd) < 1e-4 ? sin(n * a) : (cos(n * (a - d)) - cos(n * a)) / nd; }
float blurCos(float a, float n, float d) { float nd = n * d; return abs(nd) < 1e-4 ? cos(n * a) : (sin(n * a) - sin(n * (a - d))) / nd; }

vec3 shade(int kind, vec3 color, vec3 p, float foot) {
  float k = 1.0;
  vec3 d = p - vO;
  float s0 = vSW.x, s1 = vSW.y, w0 = vSW.z, w1 = vSW.w;
  if (kind == 0) {          // sol
    k += mip(0, p.x / 16.0, p.z / 16.0, foot / 16.0) + mip(1, p.x * 4.0, p.z * 4.0, foot * 4.0);
  } else if (kind == 1) {   // route
    k += mip(2, p.x * 4.0, p.z * 4.0, foot * 4.0) + mip(0, p.z / 8.0, p.x / 8.0, foot / 8.0) * 0.5;
    float s = dot(d, vU);
    float ss = (s - s0) / max(1e-6, s1 - s0);
    float wtr = max(0.035, foot / max(1e-6, s1 - s0));
    float tr = exp(-pow((ss - 0.3) / (wtr + 0.05), 2.0)) + exp(-pow((ss - 0.7) / (wtr + 0.05), 2.0));
    k -= 0.09 * tr * min(1.0, 0.06 / (wtr + 0.025));
  } else if (kind == 2) {   // murs
    float sy = p.y / 24.0, band = abs(sy - floor(sy) - 0.5);
    float kb = clamp(1.5 - foot / 24.0 * 3.0, 0.0, 1.0);
    k += (band > 0.45 ? -0.12 : 0.0) * kb + mip(3, (p.x + p.z) * 2.0, p.y * 2.0, foot * 2.0);
  } else if (kind == 3) {   // carrosserie
    float s = dot(d, vU), w = dot(d, vV);
    float ws = clamp((w - w0) / max(1e-6, w1 - w0), 0.0, 1.0), ss = clamp((s - s0) / max(1e-6, s1 - s0), 0.0, 1.0);
    k = 0.86 + 0.24 * ws + 0.18 * exp(-pow((ws - 0.72) * 9.0, 2.0));
    float e = min(min(s - s0, s1 - s), min(w - w0, w1 - w));
    float seam = max(1.2, foot * 1.5);
    if (e < seam) k *= 0.62;
    else if (abs(ss - 0.5) * (s1 - s0) < seam * 0.6 && s1 - s0 > 30.0) k *= 0.8;
    k += oct(s, w, 3.0, 0.025, foot, 31u);
  } else if (kind == 4) {   // bande de roulement
    float a = atan(dot(d, vV), dot(d, vU));
    float g = blurSin(a, 14.0, vR.y);
    float kb = clamp(1.5 - foot / (vR.x * 0.35) * 2.0, 0.0, 1.0) * vR.z;
    return clamp(rgb(0x262626u) * (1.0 + 0.55 * clamp(0.5 + 1.2 * g, 0.0, 1.0) * kb), 0.0, 1.0);
  } else if (kind == 6) {   // public des tribunes
    float s = dot(d, vU), w = p.y - vO.y;
    float far = clamp((foot - 3.0) / 8.0, 0.0, 1.0);
    vec3 seat = rgb(0x5c5c60u), avg = rgb(0x8a7c74u);
    if (far >= 1.0) return avg;
    float cs = s / 26.0;
    int cell = int(floor(cs));
    float fx = cs - float(cell);
    uint hh = hash2(cell, int(vR.x), 77u);
    if (hh % 9u == 0u) return far > 0.0 ? rgb(0x7a7270u) : seat;
    uint SH[8] = uint[8](0xd02828u, 0x2850c8u, 0xe8c020u, 0xeeeeeeu, 0x30a040u, 0xe87818u, 0x8040a0u, 0x30b0c0u);
    uint SK[3] = uint[3](0xf0c8a0u, 0xc89870u, 0x8a5a3au);
    float bob = float((hh >> 8) % 7u) * 0.8;
    vec3 c = seat;
    if (w < 36.0 + bob && abs(fx - 0.5) < 0.36) c = rgb(SH[(hh >> 4) % 8u]);
    else if (w > 39.0 + bob && w < 53.0 + bob && abs(fx - 0.5) < 0.19) c = rgb(SK[(hh >> 12) % 3u]);
    return mix(c, avg, far);
  } else if (kind == 7) {   // panneau publicitaire
    float s = dot(d, vU), w = dot(d, vV);
    float L = s1, H = w1, b = H * 0.07;
    if (s < b || s > L - b || w < b || w > H - b) return rgb(0xf2f2f2u);
    float ty0 = H * 0.27, ty1 = H * 0.73, lh = ty1 - ty0, lw = lh * 0.62, gap = lh * 0.18;
    int nl = int((L * 0.8) / (lw + gap));
    float sx0 = (L - float(nl) * (lw + gap) + gap) / 2.0;
    if (w < ty0 || w > ty1 || s < sx0 || foot > lh * 0.35) return foot > lh * 0.35 && w > ty0 && w < ty1 ? clamp(color * 1.25, 0.0, 1.0) : color;
    float ls = (s - sx0) / (lw + gap);
    int li = int(ls);
    float lx = (ls - float(li)) * (lw + gap);
    if (li >= nl || lx > lw) return color;
    int px = clamp(int(lx / lw * 3.0), 0, 2), py = clamp(int((ty1 - w) / lh * 5.0), 0, 4);
    uint glyph = hash2(li, int(vR.x), 5u) & 0x7fffu;
    bool on = ((glyph >> uint(py * 3 + px)) & 1u) != 0u || px == 0;
    return on ? rgb(0xfafafau) : color;
  } else if (kind == 8) {   // compartiment moteur vu du dessus (voir Renderer3D::shade)
    float x = dot(d, vU) / vR.x, z = dot(d, vV) / vR.x, px = foot / vR.x, ax = abs(x);
    if (px > 5.0) return rgb(0x4a3434u);
    vec3 c = rgb(0x26262au);
    float kk = 1.0;
    if (ax > 31.0) c = rgb(0x3c3c42u);
    for (int i = 0; i < 4; i++) {
      float zc = 128.0 - 22.0 * float(i), rr = length(vec2(ax - 24.0, z - zc));
      if (rr < 7.0) return rr < 3.6 ? rgb(0x0a0a0au) : clamp(rgb(0xb8b8bcu) * (1.15 - 0.25 * rr / 7.0), 0.0, 1.0);
      if (ax > 24.0 && ax < 31.0 && abs(z - zc) < 3.0) c = rgb(0x8c8c90u);
    }
    if (z > 50.0 && z < 142.0) {
      if (ax > 8.0 && ax < 21.0) {
        c = rgb(0xb81e1eu);
        float rib = abs(mod(z - 50.0, 9.0) - 4.5);
        if (rib > 3.6 && px < 2.0) kk = 0.7;
        if (ax < 9.2 || ax > 19.8) kk = 0.6;
      } else if (ax <= 8.0) {
        c = rgb(0x9c9ca4u);
        if (abs(mod(x + 40.0, 4.0) - 2.0) < 0.5 && px < 1.5) kk = 0.82;
        float rr = length(vec2(x, z - 98.0));
        if (rr < 11.0) return rr < 8.5 ? clamp(rgb(0x141416u) * (1.0 + 0.4 * (1.0 - rr / 8.5)), 0.0, 1.0) : rgb(0xd0d0d4u);
      }
    }
    return clamp(c * kk * (0.9 + 0.2 * clamp((z - 40.0) / 110.0, 0.0, 1.0)), 0.0, 1.0);
  } else if (kind == 9) {   // pare-brise teinté (voir Renderer3D::shade)
    float s = dot(d, vU), w = dot(d, vV);
    float x = s / vR.x, z = w / vR.x, px = foot / vR.x;
    float e = min(min(s - s0, s1 - s), min(w - w0, w1 - w)) / vR.x;
    if (e < max(3.0, px)) return clamp(color * 0.8, 0.0, 1.0);
    float zz = (w - w0) / max(1e-6, w1 - w0);
    vec3 c = rgb(0x22323eu) * (0.85 + 0.35 * zz);
    float hz = w0 / vR.x + 16.0, rr = length(vec2(x, (z - hz) * 1.3));
    if (rr < 11.0 && px < 4.0) c = abs(x) < 2.5 ? rgb(0x7a2020u) : (rr < 3.0 ? rgb(0x1a1a1au) : rgb(0x8a8a90u));
    float refl = exp(-pow((x * 0.55 + (z - hz) * 0.9 - 6.0) / 5.0, 2.0)) + 0.5 * exp(-pow((x * 0.55 + (z - hz) * 0.9 - 20.0) / 3.0, 2.0));
    float kb = clamp(1.5 - px / 3.0, 0.3, 1.0);
    return clamp(c * (1.0 + 0.9 * refl * kb), 0.0, 1.0);
  } else if (kind == 5) {   // flanc du pneu, jante, moyeu
    float s = dot(d, vU), w = dot(d, vV);
    float r = sqrt(s * s + w * w) / vR.x, a = atan(w, s);
    float sharp = vR.z * clamp(1.4 - abs(vR.y) * 3.0, 0.0, 1.0);
    if (r > 0.97) return rgb(0x181818u);
    if (r > 0.66) {
      float base = 1.0 + 0.25 * (r - 0.66) / 0.31;
      if (r > 0.74 && r < 0.9) {
        float am = mod(a + 2.0 * 3.14159265, 3.14159265);
        if (am > 0.35 && am < 1.25) {
          float letters = sin(am * 45.0) > -0.2 && abs(r - 0.82) < 0.06 ? 1.0 : 0.0;
          return clamp(rgb(0x2a2a2au) * (base + 3.5 * letters * sharp + 0.6 * letters * (1.0 - sharp) * 0.3), 0.0, 1.0);
        }
      }
      return clamp(rgb(0x2a2a2au) * base, 0.0, 1.0);
    }
    if (r > 0.6) return rgb(0x505050u);
    if (r > 0.24 && r < 0.56) {
      float hole = clamp((-blurCos(a, 5.0, vR.y) - 0.15) * 3.0, 0.0, 1.0);
      float avg = clamp(0.5 - 0.15 * 3.0, 0.0, 1.0);
      hole = avg + (hole - avg) * vR.z;
      return clamp(rgb(0xc0c0c0u) * (1.0 - 0.75 * hole), 0.0, 1.0);
    }
    if (r < 0.2 && r > 0.11) {
      float nut = cos(5.0 * (a - 3.14159265 / 5.0));
      if (nut > 0.8 && sharp > 0.2) return clamp(rgb(0x404040u) * (1.0 + (1.0 - sharp)), 0.0, 1.0);
    }
    return r < 0.24 ? rgb(0xd8d8d8u) : rgb(0xb0b0b0u);
  } else return color;
  return clamp(color * k, 0.0, 1.0);
}

uniform vec3 uCloudSh;   // ombre des nuages au sol : temps du ciel, pluie, orage (0 : aucune)
float chash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float cnoise(vec3 x) {
  vec3 i = floor(x), f = fract(x);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(chash(i), chash(i + vec3(1.0, 0.0, 0.0)), f.x), mix(chash(i + vec3(0.0, 1.0, 0.0)), chash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
             mix(mix(chash(i + vec3(0.0, 0.0, 1.0)), chash(i + vec3(1.0, 0.0, 1.0)), f.x), mix(chash(i + vec3(0.0, 1.0, 1.0)), chash(i + vec3(1.0)), f.x), f.y), f.z);
}
// même couche que les nuages du ciel, vue depuis le sol dans la direction du soleil : 0 (soleil) à 1 (ombre)
float cloudShadow(vec3 w, vec3 sunDir) {
  float dist = length(w - uCamPos);
  if (uCloudSh.x <= 0.0 || sunDir.y < 0.05 || dist > 60000.0) return 0.0;   // décor lointain : coordonnées trop grandes
  vec3 sd = normalize(sunDir);
  float cov = 0.56 - 0.26 * uCloudSh.y - 0.1 * uCloudSh.z, acc = 0.0;
  for (int i = 0; i < 3; i++) {
    float y = 8300.0 + float(i) * 1400.0, h = (y - 7500.0) / 5000.0;
    vec3 p = w + sd * ((y - w.y) / sd.y);
    vec3 q = p / 3400.0 + vec3(uCloudSh.x * 0.045, 0.0, uCloudSh.x * 0.02);
    float n = cnoise(q) * 0.56 + cnoise(q * 2.03 + 11.0) * 0.27 + 0.085;
    acc += clamp((n - cov) * 5.0, 0.0, 1.0) * smoothstep(0.0, 0.12, h) * smoothstep(1.0, 0.45, h);
  }
  return (1.0 - exp(-acc * 1.6)) * (1.0 - smoothstep(30000.0, 60000.0, dist));
}
void main() {
  float invz = vMisc.x >= 0.0 ? vMisc.x : gl_FragCoord.w;
  float depth = clamp(-log2(max(invz, 1e-30)) / 48.0, 0.0, 1.0);
  if (uTrans > 0.5) depth -= 1.6e-5;   // ombres et fumée : tolérance de profondeur du rendu logiciel
  gl_FragDepth = depth;
  vec3 c = vColor.rgb;
  int kind = int(vMisc.z + 0.5) - 1;
  if (kind >= 0) {
    float dist = max(length(vRel), 1e-3);
    float cosI = abs(dot(vN, vRel)) / dist;
    float foot = dist / uFocal / max(0.08, cosI);
    c = shade(kind, c, uCamPos + vRel, foot);
  }
  float wet = 0.0;   // part du reflet (couche alpha de l'image, lue par la passe finale)
  if (uRain > 0.0 && uTrans < 0.5) {
    vec3 w = uCamPos + vRel;
    if (kind == 1) {
      float pd = vnoise(w.x / 420.0, w.z / 420.0, 7u) * 0.65 + vnoise(w.x / 110.0, w.z / 110.0, 11u) * 0.35;
      wet = uRain * (0.42 + 0.5 * smoothstep(0.12, 0.34, pd));   // flaques
      c *= 1.0 - 0.42 * wet;
    } else if (kind == 0) { wet = uRain * 0.08; c *= 1.0 - 0.18 * uRain; }
    else c *= 1.0 - 0.12 * uRain;
  }
  if (uSnow > 0.0 && uTrans < 0.5 && vColor.a < 1.5 && kind != 3 && kind != 4 && kind != 5 && kind != 8 && kind != 9) {   // neige
    vec3 w = uCamPos + vRel;
    float n1 = vnoise(w.x / 260.0, w.z / 260.0, 5u), n2 = vnoise(w.x / 60.0, w.z / 60.0, 9u);
    float up = smoothstep(0.35, 0.8, abs(vN.y));
    float k = up * (0.75 + 0.25 * n1);
    if (kind == 1) k *= 0.25 + 0.55 * smoothstep(0.35, 0.75, n1 * 0.7 + n2 * 0.3);   // route : tassée, traces sombres
    else if (kind == 6) k *= 0.3;
    k = max(k, 0.12 * smoothstep(0.55, 0.8, n2));   // quelques flocons collés partout
    vec3 snowC = vec3(0.90, 0.92, 0.97) * (0.92 + 0.08 * n2);
    c = mix(c, snowC, clamp(k * uSnow, 0.0, 1.0));
  }
  if (uShadowOn != 0 && uTrans < 0.5) c *= 1.0 - uShadowK * sunShadow(uCamPos + vRel);
  if (uTrans < 0.5 && vColor.a < 1.5) c *= 1.0 - uShadowK * 1.25 * cloudShadow(uCamPos + vRel, uSunDirP);   // nuages qui passent
  if (vColor.a < 1.5) {   // pas les surfaces lumineuses (projecteurs, écrans)
    vec3 light = uAmb;
    if (uLightK > 0.0) {
      vec3 w = uCamPos + vRel;
      float dl = length(vRel);
      if (dl > 1.0) {   // phares : faisceau en cône devant la voiture
        float cone = smoothstep(0.80, 0.95, dot(vRel / dl, uFwd));
        float a = clamp(1.0 - dl / 5200.0, 0.0, 1.0);
        light += vec3(1.0, 0.96, 0.86) * (a * cone * 0.85 * uLightK);
      }
      for (int i = 0; i < uNLights; i++) {
        vec3 L = uLights[i].xyz - w;
        float a = clamp(1.0 - length(L) / uLights[i].w, 0.0, 1.0);
        light += vec3(1.0, 0.9, 0.72) * (a * a * 1.7 * uLightK);
      }
    }
    c *= light;
  }
  if (kind == 3 && uGloss > 0.0 && uTrans < 0.5) {   // carrosserie vernie : reflet du ciel, du sol et du soleil
    float dl = max(length(vRel), 1e-3);
    vec3 v = vRel / dl, n = dot(vN, v) > 0.0 ? -vN : vN;
    vec3 r = reflect(v, n);
    float day = clamp(uAmb.g * 1.25 - 0.1, 0.0, 1.0);
    vec3 hz = uFog.rgb, zn = mix(hz * 0.25, hz * vec3(0.62, 0.74, 1.0), day);
    vec3 env = r.y > 0.0 ? mix(min(hz * 1.3, vec3(1.0)), zn, pow(r.y, 0.4)) : mix(hz * 0.85, vec3(0.16, 0.2, 0.13) * uAmb, clamp(-r.y * 3.0, 0.0, 1.0));   // ligne d'horizon claire
    float cosv = clamp(dot(-v, n), 0.0, 1.0);
    float fres = 0.06 + 0.94 * pow(1.0 - cosv, 5.0);
    c = mix(c, env, clamp(fres * 0.9 + 0.11, 0.0, 0.75) * uGloss);
    float sh = uShadowOn != 0 ? 1.0 - sunShadow(uCamPos + vRel) : 1.0;
    float spec = pow(max(dot(r, uSunDirP), 0.0), 90.0) * 2.2 + pow(max(dot(r, uSunDirP), 0.0), 12.0) * 0.12;
    c += vec3(1.0, 0.96, 0.88) * spec * day * sh * (1.0 - 0.8 * uRain) * uGloss;
    if (uLightK > 0.0) {   // la nuit : éclats des projecteurs sur la carrosserie
      vec3 w = uCamPos + vRel;
      for (int i = 0; i < uNLights; i++) {
        vec3 L = uLights[i].xyz - w;
        float ll = length(L), a = clamp(1.0 - ll / (uLights[i].w * 2.0), 0.0, 1.0);
        c += vec3(1.0, 0.92, 0.76) * pow(max(dot(r, L / ll), 0.0), 60.0) * a * 1.6 * uLightK * uGloss;
      }
    }
  }
  if (uFogMax > 0.0 && (vMisc.x < 0.0 || kind >= 0))   // pas le décor à profondeur fixée sans texture (collines)
    c = mix(c, uFog.rgb, uFogMax * (1.0 - exp(-length(vRel) / uFog.w)) * (vColor.a > 1.5 ? 0.2 : 1.0));   // lumières : percent la brume
  oColor = vec4(c, uTrans > 0.5 ? vMisc.y : 1.0 - wet);
}
)";

const char *VS_FULL = R"(#version 330 core
out vec2 vUv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char *FS_SKY = R"(#version 330 core
uniform vec4 uProj;
uniform mat3 uMt;
uniform vec3 uCamPos;
uniform vec3 uBase;     // couleur du ciel de la palette (0..255)
uniform float uT;       // temps (s)
uniform sampler2D uCloud;
uniform vec3 uSunDir;   // vers le soleil
uniform float uDay;     // 1 : jour, 0 : nuit
uniform float uDusk;    // lever / coucher du soleil
uniform float uRain;    // ciel couvert
uniform float uSnow;    // neige : ciel blanc laiteux
uniform float uBow;     // arc-en-ciel (pluie avec du soleil)
uniform float uStorm;   // orage : ciel plus sombre
uniform vec4 uBolt;     // éclair : force du flash, direction (angle), forme, âge (s)
out vec4 oColor;
uniform int uCloudSteps;   // pas de la marche dans les nuages
float hash3(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise3(vec3 x) {
  vec3 i = floor(x), f = fract(x);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash3(i), hash3(i + vec3(1.0, 0.0, 0.0)), f.x), mix(hash3(i + vec3(0.0, 1.0, 0.0)), hash3(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
             mix(mix(hash3(i + vec3(0.0, 0.0, 1.0)), hash3(i + vec3(1.0, 0.0, 1.0)), f.x), mix(hash3(i + vec3(0.0, 1.0, 1.0)), hash3(i + vec3(1.0)), f.x), f.y), f.z);
}
float cloudShape(vec3 p, int oct) {
  vec3 q = p / 3400.0 + vec3(uT * 0.045, 0.0, uT * 0.02);   // dérive avec le vent
  float n = noise3(q) * 0.56 + noise3(q * 2.03 + 11.0) * 0.27;
  if (oct > 2) n += noise3(q * 4.11 + 23.0) * 0.12 + noise3(q * 8.3 + 37.0) * 0.05;
  else n += 0.085;
  float h = clamp((p.y - 7500.0) / 5000.0, 0.0, 1.0);
  float prof = smoothstep(0.0, 0.12, h) * smoothstep(1.0, 0.45, h);   // fond plat, sommet bombé
  float cov = 0.56 - 0.26 * uRain - 0.1 * uStorm;
  return clamp((n - cov) * 5.0, 0.0, 1.0) * prof;
}
float cloudDens(vec3 p) { return cloudShape(p, 4); }
float cloudDensLo(vec3 p) { return cloudShape(p, 2); }
float jag(float t, float sd) { return sin(t * 1.7 + sd * 13.0) * 0.5 + sin(t * 4.3 + sd * 29.0) * 0.3 + sin(t * 11.1 + sd * 53.0) * 0.2; }
float mipc(float u, float v, float foot) {
  float l = foot > 1.0 ? min(ceil(log2(foot)), 8.0) : 0.0;
  return textureLod(uCloud, vec2(u, v) / 256.0, l).r;
}
void main() {
  vec3 hz = uBase + (vec3(232.0, 240.0, 255.0) - uBase) * 0.62;
  vec3 zn = uBase * vec3(0.62, 0.72, 0.92);
  hz = mix(vec3(16.0, 22.0, 42.0), hz, uDay); zn = mix(vec3(3.0, 5.0, 14.0), zn, uDay);   // nuit
  hz = mix(hz, vec3(255.0, 146.0, 74.0), uDusk * 0.8); zn = mix(zn, vec3(70.0, 74.0, 140.0), uDusk * 0.45);   // crépuscule
  hz = mix(hz, vec3(150.0, 156.0, 166.0) * (0.12 + 0.88 * uDay), uRain * 0.85); zn = mix(zn, vec3(92.0, 98.0, 110.0) * (0.12 + 0.88 * uDay), uRain * 0.85);
  hz = mix(hz, vec3(214.0, 218.0, 226.0) * (0.12 + 0.88 * uDay), uSnow * 0.8); zn = mix(zn, vec3(170.0, 176.0, 188.0) * (0.12 + 0.88 * uDay), uSnow * 0.8);
  vec3 sun = uSunDir;
  float dxc = gl_FragCoord.x - uProj.z, dy = -(gl_FragCoord.y - uProj.w) / uProj.y;
  vec3 ray = uMt * vec3(dxc / uProj.x, dy, 1.0);
  float il = 1.0 / length(ray);
  float e = ray.y * il;
  float t = sqrt(clamp(e, 0.0, 1.0));
  vec3 c = hz + (zn - hz) * t;
  float sd = dot(ray, sun) * il;
  if (uDay < 0.98 && uRain < 0.5) {   // étoiles et lune la nuit
    vec3 rd = ray * il;
    if (rd.y > 0.0) {
      vec3 cell = floor(rd * 420.0);
      float hs = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
      float tw = 0.75 + 0.25 * sin(uT * (3.0 + hs * 40.0) + hs * 900.0);   // scintillement
      if (hs > 0.9975) c += vec3(230.0, 235.0, 255.0) * (hs - 0.9975) * 400.0 * tw * (1.0 - uDay) * clamp(rd.y * 6.0, 0.0, 1.0);
      {   // Voie lactée : bande autour d'un grand cercle incliné, nuages d'étoiles et poussière sombre au centre
        vec3 nb = normalize(vec3(0.62, 0.22, 0.75));
        float d = dot(rd, nb);
        vec3 ax = normalize(cross(nb, vec3(0.0, 1.0, 0.0))), ay = cross(nb, ax);
        float lon = atan(dot(rd, ay), dot(rd, ax));   // position le long de la bande
        float core = 0.5 + 0.5 * cos(lon - 0.9);       // centre galactique : plus large et plus chaud
        float wdt = 0.11 + 0.10 * core;
        float band = exp(-d * d / (wdt * wdt));
        if (band > 0.01) {
          vec3 q = rd * 9.0;
          float cl = noise3(q) * 0.5 + noise3(q * 2.1 + 5.0) * 0.3 + noise3(q * 4.7 + 9.0) * 0.2;   // nuages d'étoiles
          float dust = smoothstep(0.35, 0.75, noise3(q * 1.7 + 21.0) * 0.6 + noise3(q * 3.9 + 33.0) * 0.4) * exp(-d * d / (wdt * wdt * 0.18));
          float glow = band * (0.35 + 0.9 * cl) * (1.0 - 0.75 * dust) * (0.6 + 0.6 * core);
          vec3 mc = mix(vec3(150.0, 165.0, 205.0), vec3(215.0, 190.0, 150.0), core * core);
          float vis = (1.0 - uDay) * (1.0 - uRain) * clamp(rd.y * 4.0, 0.0, 1.0);
          c += mc * glow * 0.42 * vis;
          vec3 cell2 = floor(rd * 900.0);   // poussière d'étoiles fines dans la bande
          float h2 = fract(sin(dot(cell2, vec3(41.3, 289.1, 97.7))) * 43758.5453);
          if (h2 > 1.0 - 0.02 * band * (0.5 + cl)) c += vec3(220.0, 225.0, 255.0) * 0.55 * vis * (1.0 - 0.6 * dust);
        }
      }
    }
    {   // étoile filante : une toutes les 6 s environ, traînée qui s'efface
      float n = floor(uT / 6.0), h1 = fract(sin(n * 91.7) * 43758.5), h2 = fract(sin(n * 37.3) * 24634.6), h3 = fract(sin(n * 13.1) * 35791.3);
      float tau = uT - n * 6.0 - h1 * 3.0;
      if (h3 > 0.25 && tau > 0.0 && tau < 0.8 && rd.y > 0.0) {
        float az0 = h2 * 6.2831853, el0 = 0.3 + h3 * 0.35, da = (h1 > 0.5 ? 0.55 : -0.55), de = -0.3;
        vec2 head = vec2(az0 + da * tau, el0 + de * tau), tail = vec2(az0 + da * max(0.0, tau - 0.28), el0 + de * max(0.0, tau - 0.28));
        float el = asin(clamp(rd.y, -1.0, 1.0)), az = atan(rd.x, rd.z);
        vec2 p = vec2(mod(az - head.x + 3.14159265, 6.2831853) - 3.14159265, el - head.y);
        vec2 sg = tail - head; sg.x *= cos(el); p.x *= cos(el);
        float u = clamp(dot(p, sg) / max(dot(sg, sg), 1e-6), 0.0, 1.0);
        float dd = length(p - sg * u);
        float k = exp(-dd / 0.0012) * (1.0 - u) * sin(3.14159 * tau / 0.8);
        c += vec3(240.0, 244.0, 255.0) * k * 1.4 * (1.0 - uDay);
      }
    }
    float md = dot(rd, normalize(vec3(-uSunDir.x, abs(uSunDir.y) * 0.8 + 0.25, -uSunDir.z)));
    if (md > 0.9993) c = mix(c, vec3(236.0, 238.0, 226.0), 1.0 - uDay);
    else if (md > 0.995) c += vec3(60.0, 64.0, 80.0) * (md - 0.995) / 0.0043 * (1.0 - uDay);
  }
  if (sd > 0.9 && sun.y > -0.12 && uRain < 0.5) {
    float h = (sd - 0.9) * 10.0;
    float glow = min(1.0, h * h * h * h * 0.35 + (sd > 0.9994 ? 1.0 : sd > 0.999 ? (sd - 0.999) * 2500.0 : 0.0));
    c += (vec3(255.0, 246.0, 222.0) - c) * glow;
  }
  if (e > 0.004 && uCloudSteps > 0) {   // nuages volumétriques : marche du rayon dans une couche de bruit 3D, éclairée par le soleil
    vec3 rd = ray * il;
    const float yb = 7500.0, yt = 12500.0;
    float t0 = max(0.0, (yb - uCamPos.y) / rd.y), t1 = (yt - uCamPos.y) / rd.y;
    t1 = min(t1, t0 + 26000.0);
    if (t0 < 90000.0 && t1 > t0) {
      int steps = uCloudSteps;
      float dt = (t1 - t0) / float(steps);
      float t = t0 + dt * hash3(vec3(gl_FragCoord.xy, uT * 60.0));   // départ décalé : pas de bandes
      vec3 sunc = mix(vec3(255.0, 248.0, 236.0), vec3(255.0, 158.0, 96.0), uDusk) * (0.08 + 0.92 * uDay);
      vec3 ambc = mix(vec3(150.0, 158.0, 176.0), mix(zn, hz, 0.5), 0.35) * (0.12 + 0.88 * uDay) * mix(1.0, 0.75, uRain);
      float cosA = dot(rd, normalize(uSunDir));
      float phase = 0.55 + 0.9 * pow(max(cosA, 0.0), 8.0) + 0.25 * cosA;   // bords lumineux face au soleil
      float Tr = 1.0;
      vec3 acc = vec3(0.0);
      vec3 ls = normalize(uSunDir + vec3(0.0, 0.25, 0.0));
      for (int i = 0; i < 48; i++) {
        if (i >= steps || Tr < 0.03) break;
        vec3 q = uCamPos + rd * t;
        float dn = cloudDens(q);
        if (dn > 0.001) {
          float od = 0.0;   // ombre propre : densité vers le soleil
          for (int j = 1; j <= 3; j++) od += cloudDensLo(q + ls * (float(j) * 420.0));
          float light = exp(-od * 0.55) * (0.75 + 0.25 * (1.0 - exp(-dn * 6.0))) * 1.25;   // lumière qui a traversé le nuage
          float hh = (q.y - yb) / (yt - yb);
          vec3 col = sunc * light * phase * (1.0 - 0.6 * uRain) + ambc * (0.45 + 0.55 * hh);   // dessous gris, sommet éclairé
          float a = 1.0 - exp(-dn * dt * 0.0016);
          acc += Tr * a * col;
          Tr *= 1.0 - a;
        }
        t += dt;
      }
      float far = exp(-t0 / 60000.0) * clamp((e - 0.004) / 0.05, 0.0, 1.0);   // au loin : fondu dans le ciel
      c = mix(c, acc / max(1.0 - Tr, 1e-3), (1.0 - Tr) * far);
    }
  }
  if (uBow > 0.0) {   // arc-en-ciel : cône de 42° autour du point opposé au soleil, second arc pâle à 51°
    vec3 rd = ray * il;
    vec3 sn = normalize(sun);
    float eb = min(asin(clamp(sn.y, -1.0, 1.0)), radians(28.0));   // arc toujours assez haut pour être vu
    vec3 sb = normalize(vec3(sn.x, 0.0, sn.z) + 1e-5) * cos(eb) + vec3(0.0, sin(eb), 0.0);
    float th = degrees(acos(clamp(dot(rd, -sb), -1.0, 1.0)));
    float foot = clamp(rd.y * 14.0, 0.0, 1.0);   // pied de l'arc fondu dans l'horizon
    vec3 bow = vec3(0.0);
    float x1 = (th - 40.6) / 2.0;   // 0 : violet (intérieur), 1 : rouge (extérieur)
    if (x1 > -0.3 && x1 < 1.3) {
      vec3 sp = clamp(vec3(1.6 - abs(x1 - 0.92) * 3.4, 1.4 - abs(x1 - 0.55) * 3.6, 1.4 - abs(x1 - 0.12) * 3.6), 0.0, 1.0);
      sp += vec3(0.55, 0.0, 0.8) * clamp(1.0 - abs(x1 + 0.08) * 5.0, 0.0, 1.0) * 0.5;   // violet
      bow += sp * smoothstep(-0.3, 0.05, x1) * smoothstep(1.3, 0.95, x1);
    }
    float x2 = (53.3 - th) / 3.2;   // second arc : couleurs inversées, plus large et pâle
    if (x2 > -0.3 && x2 < 1.3) {
      vec3 sp = clamp(vec3(1.6 - abs(x2 - 0.92) * 3.4, 1.4 - abs(x2 - 0.55) * 3.6, 1.4 - abs(x2 - 0.12) * 3.6), 0.0, 1.0);
      bow += sp * 0.35 * smoothstep(-0.3, 0.05, x2) * smoothstep(1.3, 0.95, x2);
    }
    float inside = smoothstep(41.0, 37.0, th) * 0.10;   // ciel plus clair sous l'arc, bande sombre entre les deux
    float alex = smoothstep(42.6, 44.0, th) * smoothstep(50.5, 49.0, th) * 0.08;
    c = c * (1.0 + inside * uBow * foot - alex * uBow * foot) + bow * 78.0 * uBow * foot;
  }
  if (uStorm > 0.0) {
    c *= 1.0 - 0.3 * uDay;
    c = mix(c, vec3(205.0, 212.0, 235.0) * (0.45 + 0.55 * clamp(e * 3.0, 0.0, 1.0)), uBolt.x * 0.55);   // nuages illuminés
    if (uBolt.w >= 0.0 && uBolt.w < 0.35 && (uBolt.w < 0.07 || uBolt.w > 0.12)) {   // l'éclair (deux coups)
      vec3 rd = ray * il;
      float az = atan(rd.x, rd.z), el = rd.y;
      if (el > -0.01 && el < 0.34) {
        float t = (0.34 - el) * 30.0;
        float x = uBolt.y + 0.035 * jag(t, uBolt.z) + 0.012 * jag(t * 4.0, uBolt.z + 0.3);
        float d = abs(mod(az - x + 3.14159265, 6.2831853) - 3.14159265);
        float k = exp(-d / 0.0018) + exp(-d / 0.012) * 0.35;
        if (el < 0.22) {   // branche
          float xb = x + (0.22 - el) * 0.35 + 0.01 * jag(t * 3.0, uBolt.z + 0.7);
          float db = abs(mod(az - xb + 3.14159265, 6.2831853) - 3.14159265);
          k += (exp(-db / 0.0012) + exp(-db / 0.008) * 0.2) * clamp((el - 0.08) / 0.06, 0.0, 1.0);
        }
        c = mix(c, vec3(245.0, 245.0, 255.0), clamp(k, 0.0, 1.0));
      }
    }
  }
  oColor = vec4(clamp(c, 0.0, 255.0) / 255.0, 1.0);
}
)";

// lissage des bords : même algorithme que le rendu logiciel (FXAA)
const char *FS_FXAA = R"(#version 330 core
uniform sampler2D uImg;
uniform vec2 uSize;
out vec4 oColor;
float luma(vec3 c) { return floor(floor(c.r * 255.0 + 0.5) * 77.0 + floor(c.g * 255.0 + 0.5) * 150.0 + floor(c.b * 255.0 + 0.5) * 29.0) / 256.0; }
vec3 at(vec2 p) { return texelFetch(uImg, ivec2(clamp(p, vec2(0.0), uSize - 1.0)), 0).rgb; }
vec3 fetch(vec2 p) {   // lecture bilinéaire, coordonnées en pixels (centre = entier)
  p = clamp(p, vec2(0.0), uSize - 1.0);
  return texture(uImg, (p + 0.5) / uSize).rgb;
}
void main() {
  vec2 x = floor(gl_FragCoord.xy);
  vec3 cM = at(x);
  if (x.x < 1.0 || x.y < 1.0 || x.x > uSize.x - 2.0 || x.y > uSize.y - 2.0) { oColor = vec4(cM, 1.0); return; }
  vec3 cN = at(x + vec2(0, -1)), cS = at(x + vec2(0, 1)), cW = at(x + vec2(-1, 0)), cE = at(x + vec2(1, 0));
  if (cM == cN && cM == cS && cM == cW && cM == cE) { oColor = vec4(cM, 1.0); return; }
  float iM = floor(luma(cM)), iN = floor(luma(cN)), iS = floor(luma(cS)), iW = floor(luma(cW)), iE = floor(luma(cE));
  float imin = min(iM, min(min(iN, iS), min(iW, iE))), imax = max(iM, max(max(iN, iS), max(iW, iE)));
  if (imax - imin < max(16.0, floor(imax * 42.0 / 256.0))) { oColor = vec4(cM, 1.0); return; }
  float lmin = imin / 255.0, lmax = imax / 255.0;
  float lNW = floor(luma(at(x + vec2(-1, -1)))) / 255.0, lNE = floor(luma(at(x + vec2(1, -1)))) / 255.0;
  float lSW = floor(luma(at(x + vec2(-1, 1)))) / 255.0, lSE = floor(luma(at(x + vec2(1, 1)))) / 255.0;
  float dx = -((lNW + lNE) - (lSW + lSE)), dy = (lNW + lSW) - (lNE + lSE);
  float reduce = max((lNW + lNE + lSW + lSE) * 0.03125, 1.0 / 128.0);
  float rcp = 1.0 / (min(abs(dx), abs(dy)) + reduce);
  vec2 dir = clamp(vec2(dx, dy) * rcp, -8.0, 8.0);
  vec3 A = 0.5 * (fetch(x + dir * (1.0 / 3.0 - 0.5)) + fetch(x + dir * (2.0 / 3.0 - 0.5)));
  vec3 B = 0.5 * A + 0.25 * (fetch(x - dir * 0.5) + fetch(x + dir * 0.5));
  float lB = dot(B * 255.0, vec3(77.0, 150.0, 29.0)) / 65280.0;
  oColor = vec4((lB < lmin || lB > lmax) ? A : B, 1.0);
}
)";

// navigateur : relecture en RGBA octets seulement ; la passe finale range les canaux en BGRA,
// soit l'ordre mémoire des pixels ARGB du jeu
// ---- post-traitement (mode Ultra) ----
// halo : parties très claires de l'image, réduites au quart (4 lectures filtrées)
const char *FS_BRIGHT = R"(#version 330 core
uniform sampler2D uImg;
uniform vec2 uTexel;    // pixel de l'image source
in vec2 vUv;
out vec4 oColor;
void main() {
  vec3 c = 0.25 * (texture(uImg, vUv + uTexel * vec2(-1.0, -1.0)).rgb + texture(uImg, vUv + uTexel * vec2(1.0, -1.0)).rgb +
                   texture(uImg, vUv + uTexel * vec2(-1.0, 1.0)).rgb + texture(uImg, vUv + uTexel * vec2(1.0, 1.0)).rgb);
  float l = max(c.r, max(c.g, c.b));
  float k = clamp((l - 0.86) / 0.14, 0.0, 1.0);
  oColor = vec4(c * k * k, 1.0);
}
)";
// flou gaussien séparable (5 lectures filtrées = 9 pixels)
const char *FS_BLUR = R"(#version 330 core
uniform sampler2D uImg;
uniform vec2 uDir;
in vec2 vUv;
out vec4 oColor;
void main() {
  vec3 c = texture(uImg, vUv).rgb * 0.2270;
  c += (texture(uImg, vUv + uDir * 1.3846).rgb + texture(uImg, vUv - uDir * 1.3846).rgb) * 0.3162;
  c += (texture(uImg, vUv + uDir * 3.2308).rgb + texture(uImg, vUv - uDir * 3.2308).rgb) * 0.0703;
  oColor = vec4(c, 1.0);
}
)";
// composition : flou de mouvement (profondeur + caméra de l'image précédente), halo, étalonnage, vignette
const char *FS_POST = R"(#version 330 core
uniform sampler2D uImg;
uniform sampler2D uBloom;
uniform sampler2D uDepth;
uniform vec2 uSize;
uniform vec4 uProj;
uniform mat3 uMt;        // caméra -> monde
uniform vec3 uCamPos;
uniform mat3 uPrevM;     // monde -> caméra, image précédente
uniform vec3 uPrevPos;
uniform float uMotion;   // 0 : pas de flou de mouvement
uniform float uBloomK;
uniform float uRain;     // pluie : reflets sur la piste mouillée, traînées de pluie
uniform float uT;
uniform vec3 uFogC;      // couleur de la brume (reflet de secours)
uniform float uAoK;      // occlusion ambiante (recoins assombris)
uniform vec3 uSunS;      // soleil à l'écran (x, y en pixels) et force des rayons (0 : aucun)
uniform int uNLightsP;   // lampes : halo dans l'air (diffusion le long du regard)
uniform vec4 uLightsP[32];
uniform float uScatK;
uniform float uFlareK;
uniform vec3 uMist;      // brouillard au sol : force, niveau du sol, épaisseur (hauteur d'échelle)
uniform float uBeam;     // faisceaux des phares dans l'air humide (nuit : pluie, brouillard, neige)
uniform float uSnow;     // neige : flocons qui tombent
uniform float uHeat;     // mirage de chaleur sur le bitume (soleil, temps sec)
uniform vec3 uFx;        // vitesse (0 à 1), choc (0 à 1), chaleur du turbo (0 à 1)   // reflets d'objectif (à partir des parties claires floutées)
in vec2 vUv;
out vec4 oColor;
float zAt(vec2 s) {
  float d = texelFetch(uDepth, ivec2(s), 0).r;
  return d >= 0.9999 ? 1e7 : exp2(48.0 * d);
}
vec3 camAt(vec2 s, float z) { return vec3((s.x - uProj.z) * z / uProj.x, (uProj.w - s.y) * z / uProj.y, z); }
vec2 proj(vec3 p) { return vec2(uProj.z + uProj.x * p.x / p.z, uProj.w - uProj.y * p.y / p.z); }
// reflet par lancer de rayon dans l'image (profondeur + couleur) : ce qui est vu dans la flaque
vec3 reflection(vec2 s, out float found) {
  found = 0.0;
  float z = zAt(s);
  vec3 p = camAt(s, z);
  vec3 up = transpose(uMt) * vec3(0.0, 1.0, 0.0);        // haut du monde, repère caméra
  vec3 px = camAt(s + vec2(1.0, 0.0), zAt(s + vec2(1.0, 0.0))) - p, py = camAt(s + vec2(0.0, 1.0), zAt(s + vec2(0.0, 1.0))) - p;
  vec3 n = normalize(cross(py, px));
  if (dot(n, up) < 0.0) n = -n;
  if (dot(n, up) < 0.75) n = up;                           // bord ou relief : plan horizontal
  vec3 v = normalize(p), r = reflect(v, n);
  float t = max(20.0, z * 0.02);
  vec3 prev = p;
  for (int i = 0; i < 40; i++) {
    vec3 q = p + r * t;
    if (q.z < 30.0) break;
    vec2 sq = proj(q);
    if (sq.x < 0.0 || sq.y < 0.0 || sq.x >= uSize.x || sq.y >= uSize.y) break;
    float zs = zAt(sq);
    if (q.z > zs && q.z - zs < max(80.0, t * 0.35)) {      // le rayon passe derrière une surface : affinage
      vec3 a = prev, b = q;
      for (int k = 0; k < 5; k++) {
        vec3 m = (a + b) * 0.5;
        if (m.z > zAt(proj(m))) b = m; else a = m;
      }
      vec2 sh = proj(b);
      vec2 e = min(sh, uSize - sh) / (uSize * 0.08);
      found = clamp(min(e.x, e.y), 0.0, 1.0) * (1.0 - float(i) / 40.0);
      return texture(uImg, sh / uSize).rgb;
    }
    prev = q;
    t *= 1.16;
  }
  // rien touché : ciel dans la direction réfléchie s'il est à l'écran, sinon brume
  vec3 far = r * 1e6;
  if (far.z > 1.0) {
    vec2 sf = proj(far);
    if (sf.x >= 0.0 && sf.y >= 0.0 && sf.x < uSize.x && sf.y < uSize.y && zAt(sf) > 1e6) { found = 0.8; return texture(uImg, sf / uSize).rgb; }
  }
  found = 0.6;
  return uFogC;
}
float hash1(float n) { return fract(sin(n) * 43758.5453); }
// normale (repère caméra) tirée de la profondeur : du côté du voisin le plus proche (pas à cheval sur un bord)
vec3 normalAt(vec2 s, vec3 p) {
  vec3 xa = camAt(s + vec2(1.0, 0.0), zAt(s + vec2(1.0, 0.0))) - p, xb = p - camAt(s - vec2(1.0, 0.0), zAt(s - vec2(1.0, 0.0)));
  vec3 ya = camAt(s + vec2(0.0, 1.0), zAt(s + vec2(0.0, 1.0))) - p, yb = p - camAt(s - vec2(0.0, 1.0), zAt(s - vec2(0.0, 1.0)));
  vec3 dx = abs(xa.z) < abs(xb.z) ? xa : xb, dy = abs(ya.z) < abs(yb.z) ? ya : yb;
  vec3 n = normalize(cross(dy, dx));
  return dot(n, p) > 0.0 ? -n : n;   // tournée vers la caméra
}
// occlusion ambiante : part des points voisins (rayon fixe dans le monde) qui dominent la surface
float ambientOcclusion(vec2 s) {
  float z = zAt(s);
  if (z > 16000.0) return 0.0;
  vec3 p = camAt(s, z), n = normalAt(s, p);
  const float R = 200.0;
  float pr = clamp(R * uProj.x / z, 3.0, 70.0);
  float a0 = fract(sin(dot(floor(s), vec2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
  float ao = 0.0;
  for (int i = 0; i < 12; i++) {
    float fi = (float(i) + 0.5) / 12.0;
    float a = a0 + float(i) * 2.3999632;            // spirale (angle d'or)
    vec2 q = s + vec2(cos(a), sin(a)) * pr * sqrt(fi);
    if (q.x < 0.0 || q.y < 0.0 || q.x >= uSize.x || q.y >= uSize.y) continue;
    vec3 d = camAt(q, zAt(q)) - p;
    float l = length(d);
    if (l > 1.0 && l < 2.0 * R) ao += max(0.0, dot(n, d / l) - 0.12) * (1.0 - l / (2.0 * R));
  }
  return clamp(ao / 12.0 * 3.5, 0.0, 1.0) * clamp((16000.0 - z) / 5000.0, 0.0, 1.0);
}
// gouttes sur la visière : grille de cellules qui glissent, une goutte par cellule (position, taille au
// hasard) ; renvoie le décalage de lecture de l'image (réfraction) et la part de goutte
vec3 drops(vec2 uv) {
  vec2 asp = vec2(uSize.x / uSize.y, 1.0);
  vec3 res = vec3(0.0);
  for (int l = 0; l < 2; l++) {
    float sc = l == 0 ? 7.0 : 13.0;
    vec2 g = uv * asp * sc;
    float col = floor(g.x);
    float sp = 0.08 + 0.12 * hash1(col * 7.13 + float(l) * 3.1);
    g.y += uT * sp * sc * 0.25 + hash1(col * 1.7) * 9.0;   // la colonne glisse vers le bas
    vec2 id = floor(g), f = fract(g) - 0.5;
    float h = hash1(dot(id, vec2(17.1, 113.7)) + float(l) * 41.0);
    if (h < 0.55) continue;
    vec2 ctr = vec2(hash1(h * 91.0) - 0.5, hash1(h * 37.0) - 0.5) * 0.5;
    float rad = (0.13 + 0.12 * hash1(h * 13.0)) * (l == 0 ? 1.0 : 0.7);
    vec2 d = (f - ctr) * vec2(1.0, 0.8);
    float dl = length(d);
    if (dl < rad) {
      float m = smoothstep(rad, rad * 0.75, dl);
      res.xy += d / rad * 0.035 * m / sc * 7.0;   // loupe inversée
      res.z = max(res.z, m);
    } else if (f.y > ctr.y && abs(f.x - ctr.x) < rad * 0.35 && f.y - ctr.y < 0.45) {   // traînée au-dessus de la goutte
      float m = (1.0 - (f.y - ctr.y) / 0.45) * 0.5 * smoothstep(rad * 0.35, 0.0, abs(f.x - ctr.x));
      res.xy += vec2(f.x - ctr.x, 0.0) * 0.02 * m;
      res.z = max(res.z, m * 0.6);
    }
  }
  return res;
}
float vn2(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  float a = hash1(dot(i, vec2(1.0, 157.0))), b = hash1(dot(i + vec2(1.0, 0.0), vec2(1.0, 157.0)));
  float c = hash1(dot(i + vec2(0.0, 1.0), vec2(1.0, 157.0))), d = hash1(dot(i + vec2(1.0), vec2(1.0, 157.0)));
  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
// neige sur la visière : givre qui gagne les bords de la vitre (cristaux en arêtes), flocons posés en
// étoiles à six branches qui fondent en gouttelettes ; renvoie le décalage de lecture (xy) et le givre (z)
vec3 visorSnow(vec2 uv, out float starM) {
  starM = 0.0;
  vec2 asp = vec2(uSize.x / uSize.y, 1.0);
  // ouverture de la vitre (le cockpit recouvre le reste)
  float ex = min(uv.x - 0.075, 0.925 - uv.x) * asp.x, ey = min(uv.y - 0.035, 0.62 - uv.y);   // y = 0 en haut de l'image
  float e = min(ex, ey);
  vec2 q = uv * asp;
  float n = vn2(q * 7.0) * 0.5 + vn2(q * 15.0) * 0.3 + vn2(q * 33.0) * 0.2;
  float reach = 0.035 + 0.075 * n;
  float frost = smoothstep(reach, reach * 0.35, e);
  // arêtes des cristaux : bruit « en crête » à plusieurs échelles
  float rdg = 0.0, amp = 0.55;
  vec2 p = q * 22.0;
  for (int i = 0; i < 4; i++) {
    rdg += (1.0 - abs(2.0 * vn2(p) - 1.0)) * amp;
    p = mat2(1.6, 1.2, -1.2, 1.6) * p; amp *= 0.55;
  }
  frost *= 0.55 + 0.45 * smoothstep(0.55, 0.95, rdg);
  vec2 off = (vec2(vn2(q * 40.0), vn2(q * 40.0 + 7.0)) - 0.5) * 0.012 * frost;
  // flocons posés : une cellule sur deux, cycle de 7 s (étoile 2 s, puis goutte qui s'efface)
  vec2 g = q * vec2(9.0, 9.0);
  vec2 id = floor(g), f = fract(g) - 0.5;
  float h = hash1(dot(id, vec2(13.7, 71.3)));
  if (h > 0.45 && e > 0.0) {
    float tau = fract(uT / 7.0 + h * 5.3);
    vec2 ctr = (vec2(hash1(h * 31.0), hash1(h * 57.0)) - 0.5) * 0.5;
    vec2 d = f - ctr;
    float r = length(d), th = atan(d.y, d.x) + h * 6.2831;
    float rad = 0.1 + 0.08 * hash1(h * 9.0);
    if (tau < 0.3) {   // étoile à six branches et petites barbes
      float arm = abs(sin(3.0 * th)) * r;
      float barb = abs(sin(3.0 * th + 0.5)) * r;
      float sm = smoothstep(0.012, 0.0, arm) + 0.6 * smoothstep(0.01, 0.0, barb) * step(0.45 * rad, r);
      starM = clamp(sm, 0.0, 1.0) * smoothstep(rad, rad * 0.8, r) * (1.0 - smoothstep(0.2, 0.3, tau));
    } else {           // goutte de fonte : loupe inversée qui rétrécit
      float dr = rad * 0.6 * (1.0 - (tau - 0.3) / 0.7);
      if (r < dr) off += d / max(dr, 1e-3) * 0.02 * smoothstep(dr, dr * 0.6, r) / 9.0 * 4.0;
    }
  }
  return vec3(off, frost);
}
// phares : deux cônes partant de l'avant de la voiture ; lumière diffusée intégrée le long du regard
// (arrêtée par le décor), chaque point pondéré par l'ouverture du cône et la distance au phare
float headBeams(vec2 s) {
  float z = zAt(s);
  vec3 cr = camAt(s, min(z, 1e5));
  float T = min(length(cr), 6500.0);
  vec3 d = normalize(uMt * cr);
  vec3 fwd = normalize(uMt * vec3(0.0, 0.0, 1.0)), rgt = normalize(uMt * vec3(1.0, 0.0, 0.0)), up = normalize(uMt * vec3(0.0, 1.0, 0.0));
  vec3 aim = normalize(fwd - up * 0.06);   // légèrement plongeants
  float acc = 0.0;
  const int N = 20;
  float dt = T / float(N), t = dt * hash1(dot(s, vec2(1.0, 113.0)) + uT);
  for (int i = 0; i < N; i++) {
    vec3 p = uCamPos + d * t;
    for (int k = -1; k <= 1; k += 2) {
      vec3 o = uCamPos + fwd * 230.0 + rgt * (70.0 * float(k)) - up * 75.0;
      vec3 v = p - o;
      float L = length(v);
      float ca = dot(v, aim) / max(L, 1.0);
      float cone = smoothstep(0.93, 0.965, ca) * (0.5 + 0.5 * smoothstep(0.965, 0.995, ca));   // bord net, cœur plus dense
      acc += cone / (1.0 + L * L / (1100.0 * 1100.0)) * dt;
    }
    t += dt;
  }
  return acc * 0.0006;
}
void main() {
  vec2 s = gl_FragCoord.xy;
  vec3 c = texture(uImg, vUv).rgb;
  float beam = uBeam > 0.0 ? headBeams(s) * uBeam : 0.0;
  if (uFx.z > 0.01) {   // turbo : l'air chaud tremble dans le bas de l'image, devant les échappements
    float y = 1.0 - vUv.y;   // 0 en haut, 1 en bas
    float k = uFx.z * smoothstep(0.45, 0.85, y);
    vec2 o = vec2(sin(vUv.y * 90.0 + uT * 23.0) + sin(vUv.x * 57.0 - uT * 17.0), cos(vUv.x * 73.0 + uT * 19.0)) * 0.0022 * k;
    c = texture(uImg, vUv + o).rgb;
  }
  if (uFx.y > 0.01) {   // choc : couleurs dédoublées vers les bords
    vec2 q = (vUv - 0.5) * 0.012 * uFx.y;
    c = vec3(texture(uImg, vUv + q).r, c.g, texture(uImg, vUv - q).b);
  }
  float frostM = 0.0, starM = 0.0;
  if (uSnow > 0.0) {   // givre et flocons sur la visière
    vec3 vs = visorSnow(vUv, starM);
    frostM = vs.z * uSnow;
    if (frostM > 0.001 || dot(vs.xy, vs.xy) > 0.0) {
      vec2 u = vUv + vs.xy;
      vec3 bl = (texture(uImg, u + vec2(0.004, 0.0)).rgb + texture(uImg, u - vec2(0.004, 0.0)).rgb + texture(uImg, u + vec2(0.0, 0.006)).rgb + texture(uImg, u - vec2(0.0, 0.006)).rgb) * 0.25;
      c = mix(texture(uImg, u).rgb, bl, clamp(frostM * 1.5, 0.0, 1.0));
    }
  }
  float dropM = 0.0;
  if (uRain > 0.0) {
    vec3 dr = drops(vUv);
    if (dr.z > 0.0) {
      vec3 seen = texture(uImg, clamp(vUv - dr.xy * vec2(1.0, -1.0), 0.0, 1.0)).rgb;
      c = mix(c, seen * 0.92 + 0.05, dr.z * uRain);
      dropM = dr.z * uRain;
    }
  }
  if (uAoK > 0.0) c *= 1.0 - uAoK * ambientOcclusion(s);
  if (uRain > 0.0) {
    float wet = 1.0 - texture(uImg, vUv).a;
    if (wet > 0.01) {
      float found;
      vec3 rc = reflection(s, found);
      vec3 v = normalize(camAt(s, zAt(s)));
      float cosv = abs(dot(v, transpose(uMt) * vec3(0.0, 1.0, 0.0)));
      float fres = 0.2 + 0.8 * pow(1.0 - cosv, 3.0);
      c = mix(c, rc, clamp(wet * fres * found * 1.2, 0.0, 0.62));
    }
  }
  if (uHeat > 0.0) {   // mirage : au ras du bitume chaud, la route lointaine reflète le ciel et ondule
    float z = zAt(s);
    if (z > 500.0 && z < 1e6) {
      vec3 p = camAt(s, z);
      vec3 rd = normalize(uMt * p);
      float graze = -rd.y;   // angle sous l'horizon
      float k = uHeat * smoothstep(700.0, 1900.0, z) * (1.0 - smoothstep(0.03, 0.08, graze)) * step(0.0, graze);
      if (k > 0.01) {
        vec3 n = uMt * normalAt(s, p);
        vec3 src = texture(uImg, vUv).rgb;
        float mx = max(src.r, max(src.g, src.b)), mn = min(src.r, min(src.g, src.b));
        float road = smoothstep(0.9, 0.97, n.y) * (1.0 - smoothstep(0.08, 0.16, (mx - mn) / max(mx, 1e-3)));   // plat et gris : le bitume
        k *= road;
        if (k > 0.01) {
          vec2 w = vec2(sin(s.y * 0.9 + uT * 9.0) * 1.6 + sin(s.y * 2.3 - uT * 13.0) * 0.8, 0.0);   // air qui tremble
          vec3 rr = transpose(uMt) * vec3(rd.x, -rd.y, rd.z);   // rayon renvoyé vers le haut (réfraction totale)
          vec2 sm = proj(rr * 1e5) + w;
          if (sm.x >= 0.0 && sm.y >= 0.0 && sm.x < uSize.x && sm.y < uSize.y) {
            vec3 m = texture(uImg, sm / uSize).rgb;
            float fl = 0.75 + 0.25 * sin(s.x * 0.05 + uT * 3.0 + s.y * 0.3);   // nappes qui apparaissent et disparaissent
            c = mix(c, m * 0.95 + 0.03, clamp(k * fl, 0.0, 0.85));
          }
        }
      }
    }
  }
  if (uMotion > 0.0) {
    float d = texelFetch(uDepth, ivec2(s), 0).r;
    float z = d >= 0.9999 ? 1e6 : min(exp2(48.0 * d), 1e6);
    vec3 cam = vec3((s.x - uProj.z) * z / uProj.x, (uProj.w - s.y) * z / uProj.y, z);
    vec3 pc = uPrevM * (uMt * cam + uCamPos - uPrevPos);
    vec2 v = vec2(0.0);
    if (pc.z > 1.0) v = s - vec2(uProj.z + uProj.x * pc.x / pc.z, uProj.w - uProj.y * pc.y / pc.z);
    v *= 0.5 * uMotion;   // obturateur à 180°
    float vl = length(v), vmax = uSize.y * 0.03;
    if (vl > vmax) v *= vmax / vl;
    if (length(v) > 0.6) {
      vec3 acc = vec3(0.0);
      for (int i = 0; i < 9; i++) acc += texture(uImg, (s + v * (float(i) / 8.0 - 0.5)) / uSize).rgb;
      c = acc / 9.0;
    }
  }
  if (uFx.x > 0.25) {   // vitesse : flou radial, bords qui filent, centre net
    vec2 dv = vUv - vec2(0.5, 0.45);
    float k = smoothstep(0.25, 1.0, uFx.x) * smoothstep(0.12, 0.6, length(dv));
    if (k > 0.01) {
      vec3 acc = c;
      for (int i = 1; i < 7; i++) acc += texture(uImg, vUv - dv * (float(i) * 0.008 * k)).rgb;
      c = mix(c, acc / 7.0, k);
    }
  }
  if (uSnow > 0.0) {   // flocons : quatre plans, du plus proche (gros, flou, rapide) au plus lointain
    float zs = zAt(s);
    vec2 asp = vec2(uSize.x / uSize.y, 1.0);
    for (int l = 0; l < 4; l++) {
      float fl = float(l);
      float sc = 6.0 + fl * 7.0;                     // cellules par hauteur d'image
      float dist = 250.0 + fl * 700.0;               // distance du plan
      if (zs < dist) continue;                       // caché par le décor
      vec2 g = vUv * asp * sc;
      g.y += uT * (1.4 - fl * 0.22) * (1.0 + 0.5 * uFx.x) * sc * 0.12;   // chute, plus vite en roulant
      g.x += sin(uT * 0.6 + fl) * 0.6 + uFx.x * (vUv.x - 0.5) * 2.0 * sc * 0.1;
      vec2 id = floor(g), f = fract(g) - 0.5;
      float h = fract(sin(dot(id, vec2(27.1, 91.7)) + fl * 13.0) * 43758.5453);
      if (h < 0.35) continue;
      vec2 ctr = vec2(fract(h * 71.3), fract(h * 23.9)) - 0.5;
      ctr.x += sin(uT * (1.0 + h) + h * 30.0) * 0.18;   // tourbillonne
      ctr *= 0.6;
      float rad = (0.05 + 0.05 * fract(h * 9.7)) * (1.0 + (3.0 - fl) * 0.18);
      float d = length((f - ctr) * vec2(1.0, 0.85 + 0.3 * uFx.x));
      float a = smoothstep(rad, rad * (l == 0 ? 0.2 : 0.55), d) * (l == 0 ? 0.55 : 0.85 - fl * 0.12);
      c = mix(c, vec3(0.95, 0.96, 1.0) * (0.35 + 0.65 * clamp(uFogC.g * 1.2, 0.0, 1.0) + beam * 3.0), a * uSnow);   // éclairés dans les phares
    }
  }
  if (frostM > 0.001 || starM > 0.001) {   // givre blanc bleuté, éclairé par la scène
    float lum = clamp(uFogC.g * 1.15, 0.15, 1.0);
    c = mix(c, vec3(0.86, 0.92, 1.0) * (0.45 + 0.55 * lum), clamp(frostM * 0.85, 0.0, 0.85));
    c = mix(c, vec3(0.96, 0.98, 1.0) * (0.5 + 0.5 * lum), starM * uSnow * 0.9);
  }
  c += texture(uBloom, vUv).rgb * uBloomK;
  if (uFlareK > 0.0) {   // reflets d'objectif : images fantômes en face des sources claires, anneau, irisation
    vec2 fu = vec2(1.0) - vUv, gv = (vec2(0.5) - fu) * 0.36;
    vec3 fl = vec3(0.0);
    for (int i = 1; i < 6; i++) {
      vec2 o = fu + gv * float(i);
      if (o.x < 0.0 || o.y < 0.0 || o.x > 1.0 || o.y > 1.0) continue;
      float w = pow(clamp(1.0 - length(vec2(0.5) - o) / 0.7071, 0.0, 1.0), 6.0);
      vec3 tint = i == 1 ? vec3(0.5, 0.7, 1.0) : i == 2 ? vec3(1.0, 0.6, 0.4) : i == 3 ? vec3(0.6, 1.0, 0.6) : i == 4 ? vec3(0.9, 0.6, 1.0) : vec3(1.0, 0.9, 0.6);
      fl += texture(uBloom, o).rgb * w * tint;
    }
    vec2 ho = fu + normalize(gv + 1e-5) * 0.42;
    float hw = pow(clamp(1.0 - length(vec2(0.5) - ho) / 0.7071, 0.0, 1.0), 4.0);
    vec2 cs = normalize(gv + 1e-5) * 0.006;
    fl += vec3(texture(uBloom, ho - cs).r, texture(uBloom, ho).g, texture(uBloom, ho + cs).b) * hw * 0.22;
    c += fl * uFlareK * (1.0 + dropM * 2.0);
  }
  if (uMist.x > 0.0) {   // brouillard au sol : densité qui décroît avec la hauteur, intégrée le long du regard
    float z = zAt(s);
    vec3 cr = camAt(s, min(z, 1e5));
    float T = min(length(cr), 40000.0);
    vec3 d = (uMt * cr) / length(cr);
    vec3 pe = uCamPos + d * T * 0.5;   // milieu du trajet : nappes qui dérivent
    float drift = 0.7 + 0.3 * sin(pe.x * 0.00031 + uT * 0.07) * sin(pe.z * 0.00027 - uT * 0.05) + 0.15 * sin((pe.x + pe.z) * 0.0011 + uT * 0.2);
    float H = uMist.z, h0 = max(uCamPos.y - uMist.y, 0.0);
    float k = d.y * T / H;
    float od = abs(k) < 1e-3 ? T : H / d.y * (1.0 - exp(-k));   // ∫ exp(-(h0 + d.y t)/H) dt de 0 à T
    od *= exp(-h0 / H) * 0.0011 * uMist.x * drift;
    float a = 1.0 - exp(-od);
    c = mix(c, uFogC * 1.05, clamp(a, 0.0, 0.93));
  }
  if (uScatK > 0.0 && uNLightsP > 0) {
    // diffusion : pour chaque lampe, intégrale exacte de 1 / distance² le long du rayon de vue, arrêtée
    // par le décor (profondeur) -> halo volumétrique, plus dense sous la pluie
    float z = zAt(s);
    vec3 cr = camAt(s, min(z, 1e5));
    float T = length(cr);
    vec3 d = (uMt * cr) / T;
    T = min(T, 30000.0);
    vec3 acc = vec3(0.0);
    for (int i = 0; i < uNLightsP; i++) {
      vec3 lo = uLightsP[i].xyz - uCamPos;
      float b = dot(lo, d);
      float h = sqrt(max(dot(lo, lo) - b * b, 0.0)) + 140.0;
      float I = (atan((T - b) / h) - atan(-b / h)) / h;
      float fade = clamp(1.0 - length(lo) / 26000.0, 0.0, 1.0);
      acc += I * fade * clamp(uLightsP[i].w / 3200.0, 0.3, 1.0);
    }
    vec3 g = vec3(1.0, 0.86, 0.62) * min(acc * 26.0 * uScatK, 0.45);
    c += g * (1.0 - c * 0.6);   // sans brûler les parties déjà claires
  }
  if (beam > 0.001) c += vec3(1.0, 0.95, 0.84) * min(beam, 0.6) * (1.0 - c * 0.5);   // faisceaux des phares
  if (uSunS.z > 0.0) {   // rayons de soleil : le ciel visible, étiré vers le soleil (masqué par le décor)
    vec2 dv = (uSunS.xy - s) / 36.0;
    vec2 q = s + dv * hash1(dot(s, vec2(1.0, 57.0)));
    float acc = 0.0, w = 1.0;
    for (int i = 0; i < 36; i++) {
      if (q.x >= 0.0 && q.y >= 0.0 && q.x < uSize.x && q.y < uSize.y && zAt(q) > 1e6) {
        vec3 k = texture(uImg, q / uSize).rgb;
        acc += max(0.0, dot(k, vec3(0.3, 0.5, 0.2)) - 0.45) * w;
      }
      w *= 0.955; q += dv;
    }
    float fall = clamp(1.0 - length(uSunS.xy - s) / (uSize.x * 0.9), 0.0, 1.0);
    c += vec3(1.0, 0.9, 0.7) * acc / 36.0 * uSunS.z * 3.2 * fall;
  }
  if (uRain > 0.0) {   // traînées de pluie : deux couches de gouttes qui tombent en biais
    for (int l = 0; l < 2; l++) {
      float sc = l == 0 ? 1.0 : 1.9;
      float u = (s.x + (uSize.y - s.y) * 0.18) / (5.0 * sc);
      float col = floor(u);
      float h = hash1(col * 13.7 + float(l) * 71.3);
      if (h > 0.7) {
        float y = (uSize.y - s.y) / uSize.y;
        float ph = fract(y * (1.2 / sc) - uT * (1.6 + h * 1.4) / sc + h * 9.0);
        float len = 0.05 * sc;
        float a = ph < len ? (ph / len) : 0.0;
        a *= 1.0 - abs(fract(u) - 0.5) * 2.0;
        c += vec3(0.75, 0.8, 0.88) * a * 0.10 * uRain;
      }
    }
  }
  c /= max(1.0, max(c.r, max(c.g, c.b)));                        // trop clair : on garde la teinte
  c = mix(c, c * c * (3.0 - 2.0 * c), 0.22);                    // contraste doux
  float g = dot(c, vec3(0.299, 0.587, 0.114));
  c = mix(vec3(g), c, 1.10);                                      // couleurs un peu plus vives
  vec2 q = vUv - 0.5;
  c *= 1.0 - 0.28 * dot(q, q) * 1.6;                              // vignette
  oColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)";

const char *VS_SHADOW = R"(#version 330 core
layout(location = 0) in vec3 aCam;
uniform mat3 uMt;
uniform vec3 uCamPos;
uniform mat3 uLight;
uniform vec4 uShadowBox;
uniform float uShadowDepth;
void main() {
  vec3 l = uLight * (uMt * aCam + uCamPos - uShadowBox.xyz);
  gl_Position = vec4(l.xy / uShadowBox.w, l.z / uShadowDepth, 1.0);
}
)";
const char *FS_SHADOW = R"(#version 330 core
out vec4 oColor;
void main() { oColor = vec4(1.0); }
)";

#ifdef __EMSCRIPTEN__
const char *FS_SWZ = R"(#version 330 core
uniform sampler2D uImg;
out vec4 oColor;
void main() { oColor = texelFetch(uImg, ivec2(gl_FragCoord.xy), 0).bgra; }
)";
#endif

GLuint compile(GLenum type, const char *src0, std::string &err) {
#ifdef __EMSCRIPTEN__
  // WebGL2 : même source en GLSL ES 3.00, précision haute partout
  std::string es = src0;
  const std::string V = "#version 330 core";
  if (es.compare(0, V.size(), V) == 0)
    es = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;" + es.substr(V.size());
  const char *src = es.c_str();
#else
  const char *src = src0;
#endif
  GLuint s = p_glCreateShader(type);
  p_glShaderSource(s, 1, &src, nullptr);
  p_glCompileShader(s);
  GLint ok = 0;
  p_glGetShaderiv(s, K_COMPILE, &ok);
  if (!ok) {
    char log[2048] = {}; p_glGetShaderInfoLog(s, sizeof log, nullptr, log);
    err = std::string(L("compilation d'un shader : ", "shader compilation: ")) + log;
    return 0;
  }
  return s;
}

GLuint link(const char *vs, const char *fs, std::string &err) {
  GLuint v = compile(K_VERT, vs, err);
  if (!v) return 0;
  GLuint f = compile(K_FRAG, fs, err);
  if (!f) return 0;
  GLuint p = p_glCreateProgram();
  p_glAttachShader(p, v); p_glAttachShader(p, f);
  p_glLinkProgram(p);
  p_glDeleteShader(v); p_glDeleteShader(f);
  GLint ok = 0;
  p_glGetProgramiv(p, K_LINK, &ok);
  if (!ok) {
    char log[2048] = {}; p_glGetProgramInfoLog(p, sizeof log, nullptr, log);
    err = std::string(L("édition de liens d'un programme : ", "program link: ")) + log;
    return 0;
  }
  return p;
}
}  // namespace

Gpu3D::~Gpu3D() {
#ifdef __EMSCRIPTEN__
  if (webCtx_ > 0) emscripten_webgl_destroy_context(webCtx_);
#else
  if (ctx_) SDL_GL_DeleteContext(ctx_);
  if (win_) SDL_DestroyWindow(win_);
#endif
}

bool Gpu3D::init(std::string &err) {
#ifdef __EMSCRIPTEN__
  {
    EM_ASM({
      if (!document.getElementById('scrgl')) {
        var c = document.createElement('canvas');
        c.id = 'scrgl'; c.width = 16; c.height = 16; c.style.display = 'none';
        document.body.appendChild(c);
      }
    });
    const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE prev = emscripten_webgl_get_current_context();
    EmscriptenWebGLContextAttributes a;
    emscripten_webgl_init_context_attributes(&a);
    a.majorVersion = 2; a.minorVersion = 0;
    a.alpha = false; a.depth = false; a.stencil = false; a.antialias = false;
    a.preserveDrawingBuffer = false; a.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
    webCtx_ = emscripten_webgl_create_context("#scrgl", &a);
    if (webCtx_ <= 0) { err = L("WebGL2 indisponible", "WebGL2 unavailable"); webCtx_ = 0; return false; }
    emscripten_webgl_make_context_current(webCtx_);
    bool ok = build(err);
    if (ok) {
      progSwz_ = link(VS_FULL, FS_SWZ, err);
      ok = progSwz_ != 0;
      if (ok) { p_glUseProgram(progSwz_); p_glUniform1i(p_glGetUniformLocation(progSwz_, "uImg"), 5); }
    }
    if (ok) {
      const char *r = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
      name_ = std::string("WebGL2 - ") + (r ? r : "?");
    }
    if (prev > 0) emscripten_webgl_make_context_current(prev);
    ok_ = ok;
    return ok;
  }
#endif
  SDL_Window *prevWin = SDL_GL_GetCurrentWindow();
  SDL_GLContext prevCtx = SDL_GL_GetCurrentContext();
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  win_ = SDL_CreateWindow("scr-gl", 0, 0, 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!win_) { err = std::string(L("fenêtre OpenGL : ", "OpenGL window: ")) + SDL_GetError(); return false; }
  ctx_ = SDL_GL_CreateContext(win_);
  // le moteur d'affichage SDL garde ses propres réglages : on les rend au contexte précédent
  SDL_GL_ResetAttributes();
  if (!ctx_) { err = std::string(L("contexte OpenGL 3.3 : ", "OpenGL 3.3 context: ")) + SDL_GetError(); return false; }
  bool ok = loadGl() && build(err);
  if (ok) {
    const char *r = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    name_ = r ? r : "OpenGL";
  } else if (err.empty()) err = L("fonctions OpenGL 3.3 absentes", "OpenGL 3.3 functions missing");
  if (prevCtx) SDL_GL_MakeCurrent(prevWin, prevCtx);
  ok_ = ok;
  return ok;
}

bool Gpu3D::build(std::string &err) {
  progPoly_ = link(VS_POLY, FS_POLY, err);
  if (!progPoly_) return false;
  progSky_ = link(VS_FULL, FS_SKY, err);
  if (!progSky_) return false;
  progFxaa_ = link(VS_FULL, FS_FXAA, err);
  if (!progFxaa_) return false;
  p_glGenVertexArrays(1, &vaoFull_);   // passes plein écran : aucun sommet lu
  p_glGenVertexArrays(1, &vao_);
  p_glBindVertexArray(vao_);
  p_glGenBuffers(1, &vbo_); p_glGenBuffers(1, &ibo_);
  p_glBindBuffer(K_ARRAY, vbo_);
  p_glBindBuffer(K_ELEMENT, ibo_);
  const int S = 29 * 4;
  const int sizes[9] = {3, 4, 3, 3, 3, 3, 4, 3, 3};
  int off = 0;
  for (int a = 0; a < 9; a++) {
    p_glVertexAttribPointer(GLuint(a), sizes[a], GL_FLOAT, GL_FALSE, S, reinterpret_cast<const void *>(intptr_t(off * 4)));
    p_glEnableVertexAttribArray(GLuint(a));
    off += sizes[a];
  }
  // filtrage anisotrope (16x si la carte le permet) : extension quasi universelle
  float aniso = 0.f;
#ifdef __EMSCRIPTEN__
  if (emscripten_webgl_enable_extension(webCtx_, "EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF, &aniso);
#else
  if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic") || SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic")) glGetFloatv(0x84FF, &aniso);
#endif
  aniso = std::min(aniso, 16.f);
  while (glGetError() != GL_NO_ERROR) {}
  aniso_ = aniso > 1.f;
  // textures de bruit, avec leurs niveaux de mip-map
  glGenTextures(5, tex_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (int t = 0; t < 5; t++) {
    glBindTexture(GL_TEXTURE_2D, tex_[t]);
    const auto &lv = Renderer3D::mipLevels(t);
    for (size_t l = 0; l < lv.size(); l++) {
      const int n = 256 >> l;
#ifdef __EMSCRIPTEN__
      glTexImage2D(GL_TEXTURE_2D, GLint(l), 0x822D /* R16F : filtrable en WebGL2 */, n, n, 0, K_RED, GL_FLOAT, lv[l].data());
#else
      glTexImage2D(GL_TEXTURE_2D, GLint(l), K_R32F, n, n, 0, K_RED, GL_FLOAT, lv[l].data());
#endif
    }
    glTexParameteri(GL_TEXTURE_2D, K_LOD_BASE, 0);
    glTexParameteri(GL_TEXTURE_2D, K_LEVEL_MAX, GLint(lv.size()) - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2703 /* GL_LINEAR_MIPMAP_LINEAR : trilinéaire, pas de bandes */);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (aniso > 1.f) glTexParameterf(GL_TEXTURE_2D, 0x84FE /* MAX_ANISOTROPY */, aniso);   // sol et route nets jusqu'au loin, vus en rasant
  }
  p_glUseProgram(progPoly_);
  for (int t = 0; t < 4; t++) {
    char nm[16]; std::snprintf(nm, sizeof nm, "uTex[%d]", t);
    p_glUniform1i(p_glGetUniformLocation(progPoly_, nm), t);
  }
  p_glUseProgram(progSky_);
  p_glUniform1i(p_glGetUniformLocation(progSky_, "uCloud"), 4);
  p_glUseProgram(progFxaa_);
  p_glUniform1i(p_glGetUniformLocation(progFxaa_, "uImg"), 5);
  p_glGenFramebuffers(2, fbo_);
  glGenTextures(2, color_);
  glGenTextures(1, &depth_);   // profondeur en texture : lue par le flou de mouvement
  {   // MSAA : 8 échantillons par pixel sur PC, 4 dans le navigateur (selon ce que la carte accepte)
    GLint mx = 0; glGetIntegerv(0x8D57 /* GL_MAX_SAMPLES */, &mx);
#ifdef __EMSCRIPTEN__
    msaa_ = std::min<int>(4, mx);
#else
    msaa_ = std::min<int>(8, mx);
#endif
    if (msaa_ >= 2) { p_glGenFramebuffers(1, &msFbo_); p_glGenRenderbuffers(1, &msColor_); p_glGenRenderbuffers(1, &msDepth_); }
    else msaa_ = 0;
  }
  progBright_ = link(VS_FULL, FS_BRIGHT, err);
  progBlur_ = progBright_ ? link(VS_FULL, FS_BLUR, err) : 0;
  progPost_ = progBlur_ ? link(VS_FULL, FS_POST, err) : 0;
  if (!progPost_) return false;
  p_glUseProgram(progBright_); p_glUniform1i(p_glGetUniformLocation(progBright_, "uImg"), 5);
  p_glUseProgram(progBlur_); p_glUniform1i(p_glGetUniformLocation(progBlur_, "uImg"), 5);
  p_glUseProgram(progPost_);
  p_glUniform1i(p_glGetUniformLocation(progPost_, "uImg"), 5);
  p_glUniform1i(p_glGetUniformLocation(progPost_, "uBloom"), 7);
  p_glUniform1i(p_glGetUniformLocation(progPost_, "uDepth"), 8);
  p_glGenFramebuffers(2, bloomFbo_);
  glGenTextures(2, bloomTex_);
  if (glGetError() != GL_NO_ERROR) { err = L("erreur OpenGL à la préparation", "OpenGL error during setup"); return false; }
  // ombres du soleil : carte des profondeurs vue du soleil (unité de texture 6) ; facultatives : en
  // cas d'échec (mémoire de la carte graphique), le rendu continue sans elles
  {   // herbe instanciée (facultative : sans elle, le reste marche)
    std::string e2;
    progGrass_ = link(VS_GRASS, FS_GRASS, e2);
    if (progGrass_) {
      p_glGenVertexArrays(1, &vaoGrass_);
      p_glBindVertexArray(vaoGrass_);
      p_glGenBuffers(1, &vboGrass_);
      p_glBindBuffer(K_ARRAY, vboGrass_);
      float bl[7 * 2 * 2];
      for (int i = 0; i < 7; i++) {
        const float t = float(i) / 6.f;
        bl[i * 4] = t; bl[i * 4 + 1] = -1.f; bl[i * 4 + 2] = t; bl[i * 4 + 3] = 1.f;
      }
      p_glBufferData(K_ARRAY, ptrdiff_t(sizeof bl), bl, 0x88E4 /* GL_STATIC_DRAW */);
      p_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
      p_glEnableVertexAttribArray(0);
      glGenTextures(1, &grassTex_);
      p_glUseProgram(progGrass_);
      p_glUniform1i(p_glGetUniformLocation(progGrass_, "uMask"), 9);
      p_glUniform1i(p_glGetUniformLocation(progGrass_, "uShadow"), 6);
    }
  }
  progShadow_ = link(VS_SHADOW, FS_SHADOW, err);
  if (!progShadow_) { err.clear(); return true; }
  p_glUseProgram(progPoly_);
  p_glUniform1i(p_glGetUniformLocation(progPoly_, "uShadow"), 6);
  glGenTextures(1, &shadowTex_);
  glBindTexture(GL_TEXTURE_2D, shadowTex_);
  glTexImage2D(GL_TEXTURE_2D, 0, K_DEPTH24, SHADOW_N, SHADOW_N, 0, 0x1902 /* GL_DEPTH_COMPONENT */, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
  p_glGenFramebuffers(1, &shadowFbo_);
  p_glBindFramebuffer(K_FB, shadowFbo_);
  p_glFramebufferTexture2D(K_FB, K_DEPTH_ATT, GL_TEXTURE_2D, shadowTex_, 0);
  { const GLenum none = GL_NONE; p_glDrawBuffers(1, &none); glReadBuffer(GL_NONE); }
  if (glGetError() != GL_NO_ERROR || p_glCheckFramebufferStatus(K_FB) != K_FB_OK) { glDeleteTextures(1, &shadowTex_); shadowTex_ = 0; }   // sans ombres
  p_glBindFramebuffer(K_FB, 0);
  while (glGetError() != GL_NO_ERROR) {}
  return true;
}

void Gpu3D::resize(int W, int H) {
  if (W == W_ && H == H_) return;
  W_ = W; H_ = H;
  for (int k = 0; k < 2; k++) {
    glBindTexture(GL_TEXTURE_2D, color_[k]);
    glTexImage2D(GL_TEXTURE_2D, 0, K_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);   // GL_CLAMP_TO_EDGE
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    p_glBindFramebuffer(K_FB, fbo_[k]);
    p_glFramebufferTexture2D(K_FB, K_COLOR0, GL_TEXTURE_2D, color_[k], 0);
  }
  glBindTexture(GL_TEXTURE_2D, depth_);
  glTexImage2D(GL_TEXTURE_2D, 0, K_DEPTH24, W, H, 0, 0x1902 /* GL_DEPTH_COMPONENT */, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
  p_glBindFramebuffer(K_FB, fbo_[0]);
  p_glFramebufferTexture2D(K_FB, K_DEPTH_ATT, GL_TEXTURE_2D, depth_, 0);
  if (msaa_) {
    while (glGetError() != GL_NO_ERROR) {}
    p_glBindRenderbuffer(K_RB, msColor_); p_glRenderbufferStorageMultisample(K_RB, msaa_, K_RGBA8, W, H);
    p_glBindRenderbuffer(K_RB, msDepth_); p_glRenderbufferStorageMultisample(K_RB, msaa_, K_DEPTH24, W, H);
    p_glBindFramebuffer(K_FB, msFbo_);
    p_glFramebufferRenderbuffer(K_FB, K_COLOR0, K_RB, msColor_);
    p_glFramebufferRenderbuffer(K_FB, K_DEPTH_ATT, K_RB, msDepth_);
    if (glGetError() != GL_NO_ERROR || p_glCheckFramebufferStatus(K_FB) != K_FB_OK) msaa_ = 0;   // refusé : rendu direct, sans MSAA
  }
  BW_ = std::max(1, W / 4); BH_ = std::max(1, H / 4);
  for (int k = 0; k < 2; k++) {
    glBindTexture(GL_TEXTURE_2D, bloomTex_[k]);
    glTexImage2D(GL_TEXTURE_2D, 0, K_RGBA8, BW_, BH_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    p_glBindFramebuffer(K_FB, bloomFbo_[k]);
    p_glFramebufferTexture2D(K_FB, K_COLOR0, GL_TEXTURE_2D, bloomTex_[k], 0);
  }
  havePrev_ = false;
}

bool Gpu3D::render(const Renderer3D &r, uint32_t *out) {
  if (!ok_ || failed_ || r.W_ <= 0 || r.H_ <= 0) return false;
#ifdef __EMSCRIPTEN__
  const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE prevWeb = emscripten_webgl_get_current_context();
  if (emscripten_webgl_make_context_current(webCtx_) != EMSCRIPTEN_RESULT_SUCCESS) { failed_ = true; return false; }
  auto restore = [&] { if (prevWeb > 0) emscripten_webgl_make_context_current(prevWeb); };
#else
  SDL_Window *prevWin = SDL_GL_GetCurrentWindow();
  SDL_GLContext prevCtx = SDL_GL_GetCurrentContext();
  if (SDL_GL_MakeCurrent(win_, ctx_) != 0) { failed_ = true; return false; }
  auto restore = [&] { if (prevCtx) SDL_GL_MakeCurrent(prevWin, prevCtx); };
#endif
  resize(r.W_, r.H_);
  p_glBindFramebuffer(K_FB, fbo_[0]);
  if (p_glCheckFramebufferStatus(K_FB) != K_FB_OK) { failed_ = true; restore(); return false; }
  const unsigned sceneFbo = msaa_ ? msFbo_ : fbo_[0];
  p_glBindFramebuffer(K_FB, sceneFbo);
  glViewport(0, 0, r.W_, r.H_);
  const Camera &c = r.cam_;
  // heure du jour : hauteur du soleil -> jour, crépuscule, nuit ; direction du soleil (même azimut
  // que l'éclairage de la piste)
  auto smooth = [](double a, double b, double x) { double t = std::clamp((x - a) / (b - a), 0.0, 1.0); return t * t * (3 - 2 * t); };
  const double elevD = r.sunElev_, elev = elevD * 3.14159265358979 / 180;
  const double day = smooth(-6, 10, elevD), dusk = std::clamp(1 - std::fabs(elevD - 3) / 14, 0.0, 1.0);
  const double azx = 0.6585, azz = 0.7526;
  const double sunD[3] = {azx * std::cos(elev), std::sin(elev), azz * std::cos(elev)};
  float amb[3];
  {
    const double dayC[3] = {1 + (1.0 - 1) * dusk, 1 + (0.78 - 1) * dusk, 1 + (0.6 - 1) * dusk}, nightC[3] = {0.22, 0.26, 0.40};
    const double fl[3] = {0.75, 0.8, 0.95};   // éclair : lumière blanche bleutée sur toute la scène
    for (int k = 0; k < 3; k++)
      amb[k] = float((nightC[k] + (dayC[k] - nightC[k]) * day) * (1 - 0.28 * r.rain_ * day) * (r.storm_ ? 1 - 0.3 * day : 1.0) * (1 - 0.12 * r.snow_ * day) + fl[k] * r.flash_);
  }
  float mt[9];
  for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) mt[i * 3 + j] = float(r.M_[i][j]);   // M en lignes = M^T en colonnes
  auto chan = [](uint32_t v, int sh) { return float((v >> sh) & 255) / 255.f; };
  glClearColor(chan(r.bg_, 16), chan(r.bg_, 8), chan(r.bg_, 0), 1.f);
#ifdef __EMSCRIPTEN__
  glClearDepthf(1.f);
#else
  glClearDepth(1.0);
#endif
  glDepthMask(GL_TRUE);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  if (r.sky_) {   // ciel derrière tout
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND);
    p_glUseProgram(progSky_);
    p_glUniform4f(p_glGetUniformLocation(progSky_, "uProj"), float(c.focal), float(c.focalY), float(c.cx), float(c.cy));
    p_glUniformMatrix3fv(p_glGetUniformLocation(progSky_, "uMt"), 1, GL_FALSE, mt);
    p_glUniform3f(p_glGetUniformLocation(progSky_, "uCamPos"), float(c.pos.x), float(c.pos.y), float(c.pos.z));
    p_glUniform3f(p_glGetUniformLocation(progSky_, "uBase"), float((r.skyBase_ >> 16) & 255), float((r.skyBase_ >> 8) & 255), float(r.skyBase_ & 255));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uT"), float(r.skyT_));
    p_glUniform3f(p_glGetUniformLocation(progSky_, "uSunDir"), float(sunD[0]), float(sunD[1]), float(sunD[2]));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uDay"), float(day));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uDusk"), float(dusk));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uRain"), float(std::max(r.rain_, 0.7 * r.snow_)));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uSnow"), float(r.snow_));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uBow"), float(r.post_ && !r.storm_ ? r.rain_ * smooth(4, 14, elevD) : 0.0));
    p_glUniform1f(p_glGetUniformLocation(progSky_, "uStorm"), r.storm_ ? 1.f : 0.f);
#ifdef __EMSCRIPTEN__
    p_glUniform1i(p_glGetUniformLocation(progSky_, "uCloudSteps"), r.post_ ? 20 : 0);
#else
    p_glUniform1i(p_glGetUniformLocation(progSky_, "uCloudSteps"), r.post_ ? 40 : 0);
#endif
    p_glUniform4f(p_glGetUniformLocation(progSky_, "uBolt"), float(r.flash_), float(r.boltAz_), float(r.boltSeed_), r.storm_ ? float(r.boltAge_) : -1.f);
    p_glActiveTexture(K_TEX0 + 4); glBindTexture(GL_TEXTURE_2D, tex_[4]);
    p_glBindVertexArray(vaoFull_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  // polygones : sommets (repère caméra, découpés au plan proche) et réglages de texture
  auto fill = [&](const std::vector<Renderer3D::SPoly> &L) {
    vtx_.clear(); idx_.clear(); runs_.clear();
    for (const auto &p : L) {
      const bool fixed = p.fixedDepth >= 0;
      if (runs_.empty() || runs_.back().fixed != fixed) runs_.push_back({idx_.size(), 0, fixed});
      const unsigned base = unsigned(vtx_.size() / 29);
      const Renderer3D::TexPlane *tp = p.tex >= 0 ? &r.texs_[size_t(p.tex)] : nullptr;
      for (int i = 0; i < p.cn; i++) {
        const Vec3 &v = r.cv_[size_t(p.cfirst + i)];
        float row[29] = {float(v.x), float(v.y), float(v.z), chan(p.color, 16), chan(p.color, 8), chan(p.color, 0), p.emis ? 2.f : 1.f,
                         p.fixedDepth, p.alpha, float(tp ? tp->t.kind + 1 : 0)};
        if (tp) {
          const TexInfo &t = tp->t;
          const float o9[9] = {float(t.o.x), float(t.o.y), float(t.o.z), float(t.u.x), float(t.u.y), float(t.u.z), float(t.v.x), float(t.v.y), float(t.v.z)};
          std::memcpy(row + 10, o9, sizeof o9);
          row[19] = float(t.s0); row[20] = float(t.s1); row[21] = float(t.w0); row[22] = float(t.w1);
          row[23] = float(t.r); row[24] = float(t.blur); row[25] = float(t.contrast);
          row[26] = float(tp->n.x); row[27] = float(tp->n.y); row[28] = float(tp->n.z);
        }
        vtx_.insert(vtx_.end(), row, row + 29);
      }
      for (int i = 1; i + 1 < p.cn; i++) { idx_.push_back(base); idx_.push_back(base + unsigned(i)); idx_.push_back(base + unsigned(i) + 1); }
      runs_.back().count = idx_.size() - runs_.back().first;
    }
    p_glBindVertexArray(vao_);
    p_glBindBuffer(K_ARRAY, vbo_);
    p_glBufferData(K_ARRAY, ptrdiff_t(vtx_.size() * 4), vtx_.data(), K_STREAM);
    p_glBindBuffer(K_ELEMENT, ibo_);
    p_glBufferData(K_ELEMENT, ptrdiff_t(idx_.size() * 4), idx_.data(), K_STREAM);
  };
  p_glUseProgram(progPoly_);
  p_glUniform4f(p_glGetUniformLocation(progPoly_, "uProj"), float(c.focal), float(c.focalY), float(c.cx), float(c.cy));
  p_glUniform2f(p_glGetUniformLocation(progPoly_, "uSize"), float(r.W_), float(r.H_));
  p_glUniformMatrix3fv(p_glGetUniformLocation(progPoly_, "uMt"), 1, GL_FALSE, mt);
  p_glUniform3f(p_glGetUniformLocation(progPoly_, "uCamPos"), float(c.pos.x), float(c.pos.y), float(c.pos.z));
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uFocal"), float(c.focal));
  {   // brume : dorée au crépuscule, sombre la nuit
    double f[3] = {((r.fogC_ >> 16) & 255) / 255.0, ((r.fogC_ >> 8) & 255) / 255.0, (r.fogC_ & 255) / 255.0};
    const double du[3] = {0.98, 0.66, 0.48}, ni[3] = {0.05, 0.06, 0.11};
    const double gr[3] = {0.55, 0.58, 0.63};   // pluie : brume grise et plus dense
    for (int k = 0; k < 3; k++) {
      f[k] += (du[k] - f[k]) * dusk * 0.55 * (1 - r.rain_); f[k] += (gr[k] - f[k]) * r.rain_ * 0.85;
      { const double sn[3] = {0.84, 0.86, 0.9}; f[k] += (sn[k] - f[k]) * r.snow_ * 0.85; }   // neige : brume blanche
      f[k] = ni[k] + (f[k] - ni[k]) * day;
      if (r.storm_) f[k] = f[k] * (1 - 0.3 * day) + 0.35 * r.flash_;
      fogRGB_[k] = float(std::min(1.0, f[k]));
    }
    p_glUniform4f(p_glGetUniformLocation(progPoly_, "uFog"), float(f[0]), float(f[1]), float(f[2]), float(r.fogD_ * (1 - 0.45 * r.rain_) * (1 - 0.5 * r.snow_)));
  }
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uRain"), float(r.rain_));
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uSnow"), float(r.snow_));
  p_glUniform3f(p_glGetUniformLocation(progPoly_, "uSunDirP"), float(sunD[0]), float(sunD[1]), float(sunD[2]));
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uGloss"), r.post_ ? 1.f : 0.f);
  p_glUniform3f(p_glGetUniformLocation(progPoly_, "uAmb"), amb[0], amb[1], amb[2]);
  {   // lampes : les 32 plus proches de la caméra
    std::vector<std::pair<double, size_t>> closest;
    for (size_t i = 0; i < r.lights_.size(); i++) {
      const Vec3 &q = r.lights_[i].p;
      closest.push_back({(q.x - c.pos.x) * (q.x - c.pos.x) + (q.y - c.pos.y) * (q.y - c.pos.y) + (q.z - c.pos.z) * (q.z - c.pos.z), i});
    }
    std::sort(closest.begin(), closest.end());
    const int nl = int(std::min<size_t>(closest.size(), 32));
    float lv[32 * 4] = {};
    for (int i = 0; i < nl; i++) {
      const auto &L = r.lights_[closest[size_t(i)].second];
      lv[i * 4] = float(L.p.x); lv[i * 4 + 1] = float(L.p.y); lv[i * 4 + 2] = float(L.p.z); lv[i * 4 + 3] = float(L.range);
    }
    p_glUniform1i(p_glGetUniformLocation(progPoly_, "uNLights"), nl);
    if (nl) p_glUniform4fv(p_glGetUniformLocation(progPoly_, "uLights"), nl, lv);
    std::memcpy(lightV_, lv, sizeof lv); nLight_ = nl;
    scatK_ = float((1 - day) * (0.6 + 0.5 * r.rain_ + 0.9 * r.mist_));
    p_glUniform1f(p_glGetUniformLocation(progPoly_, "uLightK"), float(1 - day));
    p_glUniform3f(p_glGetUniformLocation(progPoly_, "uFwd"), float(r.M_[2][0]), float(r.M_[2][1]), float(r.M_[2][2]));
  }
  const float shadowK = float(0.45 * smooth(2, 14, elevD) * (1 - 0.8 * r.rain_) * (1 - 0.6 * r.mist_) * (1 - 0.7 * r.snow_));
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uShadowK"), shadowK);
  const float cloudSh[3] = {r.post_ ? float(std::max(1e-3, r.skyT_)) : 0.f, float(r.rain_), r.storm_ ? 1.f : 0.f};
  p_glUniform3f(p_glGetUniformLocation(progPoly_, "uCloudSh"), cloudSh[0], cloudSh[1], cloudSh[2]);
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uAniso"), aniso_ ? 1.f : 0.f);
  p_glUniform1f(p_glGetUniformLocation(progPoly_, "uFogMax"), r.fog_ ? float(r.fogMax_) : 0.f);
  for (int t = 0; t < 4; t++) { p_glActiveTexture(K_TEX0 + GLenum(t)); glBindTexture(GL_TEXTURE_2D, tex_[t]); }
  const GLint uTrans = p_glGetUniformLocation(progPoly_, "uTrans");
  glEnable(GL_DEPTH_TEST);
  // surfaces opaques : même ordre que le rendu logiciel ; à profondeur égale, le premier dessiné reste
  // (sauf décor lointain à profondeur fixée, où le dernier l'emporte : ordre des collines)
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  p_glUniform1f(uTrans, 0.f);
  fill(r.polys_);
  // ombres du soleil : profondeur de la scène vue du soleil (projection orthogonale), puis chaque
  // pixel compare sa distance au soleil à celle de la carte
  const bool shadows = r.sunShadows_ && shadowTex_ && progShadow_ && shadowK > 0.01f;
  float shLm[9] = {}, shBox[4] = {}, shD = 1;
  if (shadows) {
    const double SL[3] = {sunD[0], sunD[1], sunD[2]};   // vers le soleil (plus bas : ombres plus longues)
    double sl = std::sqrt(SL[0] * SL[0] + SL[1] * SL[1] + SL[2] * SL[2]);
    const double dz[3] = {-SL[0] / sl, -SL[1] / sl, -SL[2] / sl};   // direction de la lumière
    double rx[3] = {dz[2], 0, -dz[0]}; double rl = std::hypot(rx[0], rx[2]); rx[0] /= rl; rx[2] /= rl;
    const double up[3] = {dz[1] * rx[2] - dz[2] * rx[1], dz[2] * rx[0] - dz[0] * rx[2], dz[0] * rx[1] - dz[1] * rx[0]};
    const double R = 7000, D = 30000;
    // centre : devant la caméra, calé sur la grille des pixels de la carte (pas de scintillement)
    double fx = r.M_[2][0], fz = r.M_[2][2], fl = std::hypot(fx, fz);
    if (fl > 1e-6) { fx /= fl; fz /= fl; } else { fx = 0; fz = 0; }
    double cx = c.pos.x + fx * R * 0.55, cy = c.pos.y, cz = c.pos.z + fz * R * 0.55;
    const double tex = 2 * R / SHADOW_N;
    double a = cx * rx[0] + cy * rx[1] + cz * rx[2], b = cx * up[0] + cy * up[1] + cz * up[2], d = cx * dz[0] + cy * dz[1] + cz * dz[2];
    a = std::floor(a / tex) * tex; b = std::floor(b / tex) * tex;
    cx = rx[0] * a + up[0] * b + dz[0] * d; cy = rx[1] * a + up[1] * b + dz[1] * d; cz = rx[2] * a + up[2] * b + dz[2] * d;
    // matrice monde -> soleil, rangée en colonnes (lignes : droite, haut, direction)
    const float lm[9] = {float(rx[0]), float(up[0]), float(dz[0]), float(rx[1]), float(up[1]), float(dz[1]), float(rx[2]), float(up[2]), float(dz[2])};
    p_glUseProgram(progShadow_);
    p_glUniformMatrix3fv(p_glGetUniformLocation(progShadow_, "uMt"), 1, GL_FALSE, mt);
    p_glUniform3f(p_glGetUniformLocation(progShadow_, "uCamPos"), float(c.pos.x), float(c.pos.y), float(c.pos.z));
    p_glUniformMatrix3fv(p_glGetUniformLocation(progShadow_, "uLight"), 1, GL_FALSE, lm);
    p_glUniform4f(p_glGetUniformLocation(progShadow_, "uShadowBox"), float(cx), float(cy), float(cz), float(R));
    std::memcpy(shLm, lm, sizeof lm); shBox[0] = float(cx); shBox[1] = float(cy); shBox[2] = float(cz); shBox[3] = float(R); shD = float(D);
    p_glUniform1f(p_glGetUniformLocation(progShadow_, "uShadowDepth"), float(D));
    p_glBindFramebuffer(K_FB, shadowFbo_);
    glViewport(0, 0, SHADOW_N, SHADOW_N);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDepthFunc(GL_LESS);
    glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.5f, 2.f);
    for (const Run &run : runs_)
      if (!run.fixed) glDrawElements(GL_TRIANGLES, GLsizei(run.count), GL_UNSIGNED_INT, reinterpret_cast<const void *>(run.first * 4));
    glDisable(GL_POLYGON_OFFSET_FILL);
    p_glBindFramebuffer(K_FB, sceneFbo);
    glViewport(0, 0, r.W_, r.H_);
    p_glUseProgram(progPoly_);
    p_glUniformMatrix3fv(p_glGetUniformLocation(progPoly_, "uLight"), 1, GL_FALSE, lm);
    p_glUniform4f(p_glGetUniformLocation(progPoly_, "uShadowBox"), float(cx), float(cy), float(cz), float(R));
    p_glUniform1f(p_glGetUniformLocation(progPoly_, "uShadowDepth"), float(D));
    p_glActiveTexture(K_TEX0 + 6); glBindTexture(GL_TEXTURE_2D, shadowTex_);
  }
  p_glUniform1i(p_glGetUniformLocation(progPoly_, "uShadowOn"), shadows ? 1 : 0);
  for (const Run &run : runs_) {
    glDepthFunc(run.fixed ? GL_LEQUAL : GL_LESS);
    glDrawElements(GL_TRIANGLES, GLsizei(run.count), GL_UNSIGNED_INT, reinterpret_cast<const void *>(run.first * 4));
  }
  if (r.grass_.on && progGrass_ && r.grass_.mask) {   // herbe : des dizaines de milliers de brins en un seul appel
    const auto &g = r.grass_;
    p_glActiveTexture(K_TEX0 + 9); glBindTexture(GL_TEXTURE_2D, grassTex_);
    if (grassVer_ != g.version) {
      grassVer_ = g.version;
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexImage2D(GL_TEXTURE_2D, 0, 0x8229 /* GL_R8 */, g.mw, g.mh, 0, K_RED, GL_UNSIGNED_BYTE, g.mask);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    }
    p_glUseProgram(progGrass_);
    const GLuint pg = progGrass_;
    p_glUniform4f(p_glGetUniformLocation(pg, "uProj"), float(c.focal), float(c.focalY), float(c.cx), float(c.cy));
    p_glUniform2f(p_glGetUniformLocation(pg, "uSize"), float(r.W_), float(r.H_));
    p_glUniformMatrix3fv(p_glGetUniformLocation(pg, "uMt"), 1, GL_FALSE, mt);
    p_glUniform3f(p_glGetUniformLocation(pg, "uCamPos"), float(c.pos.x), float(c.pos.y), float(c.pos.z));
    p_glUniform4f(p_glGetUniformLocation(pg, "uBox"), float(g.x0), float(g.z0), float(g.cell * g.mw), float(g.cell * g.mh));
#ifdef __EMSCRIPTEN__
    const float spacing = 20.f; const int N = 300;   // navigateur : un peu moins de brins
#else
    const float spacing = 12.f; const int N = 560;   // 310 000 brins autour de la caméra
#endif
    p_glUniform1f(p_glGetUniformLocation(pg, "uGround"), float(g.gy));
    p_glUniform1f(p_glGetUniformLocation(pg, "uTime"), float(g.time));
    p_glUniform1f(p_glGetUniformLocation(pg, "uWind"), float(g.wind));
    p_glUniform1f(p_glGetUniformLocation(pg, "uSpacing"), spacing);
    p_glUniform1f(p_glGetUniformLocation(pg, "uRadius"), spacing * float(N) * 0.5f);
    p_glUniform1i(p_glGetUniformLocation(pg, "uN"), N);
    p_glUniform3f(p_glGetUniformLocation(pg, "uAmb"), amb[0], amb[1], amb[2]);
    p_glUniform3f(p_glGetUniformLocation(pg, "uSunDirP"), float(sunD[0]), float(sunD[1]), float(sunD[2]));
    p_glUniform4f(p_glGetUniformLocation(pg, "uFog"), fogRGB_[0], fogRGB_[1], fogRGB_[2], float(r.fogD_ * (1 - 0.45 * r.rain_)));
    p_glUniform1f(p_glGetUniformLocation(pg, "uFogMax"), r.fog_ ? float(r.fogMax_) : 0.f);
    p_glUniform1f(p_glGetUniformLocation(pg, "uShadowK"), shadowK);
    p_glUniform3f(p_glGetUniformLocation(pg, "uCloudSh"), cloudSh[0], cloudSh[1], cloudSh[2]);
    p_glUniform1f(p_glGetUniformLocation(pg, "uSnow"), float(r.snow_));
    p_glUniform1f(p_glGetUniformLocation(pg, "uSnowV"), float(r.snow_));
    p_glUniform1i(p_glGetUniformLocation(pg, "uNLights"), nLight_);
    if (nLight_) p_glUniform4fv(p_glGetUniformLocation(pg, "uLights"), nLight_, lightV_);
    p_glUniform1f(p_glGetUniformLocation(pg, "uLightK"), float(1 - day));
    p_glUniform1i(p_glGetUniformLocation(pg, "uShadowOn"), shadows ? 1 : 0);
    if (shadows) {
      p_glUniformMatrix3fv(p_glGetUniformLocation(pg, "uLight"), 1, GL_FALSE, shLm);
      p_glUniform4f(p_glGetUniformLocation(pg, "uShadowBox"), shBox[0], shBox[1], shBox[2], shBox[3]);
      p_glUniform1f(p_glGetUniformLocation(pg, "uShadowDepth"), shD);
    }
    p_glBindVertexArray(vaoGrass_);
    glDepthFunc(GL_LESS);
    p_glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 14, N * N);
    p_glBindVertexArray(vao_);
    p_glUseProgram(progPoly_);
  }
  // ombres et fumée : testées contre la profondeur sans l'écrire, mélangées dans l'ordre d'envoi
  if (!r.trans_.empty()) {
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);   // la couche alpha garde la part de reflet
    p_glUniform1f(uTrans, 1.f);
    glDepthFunc(GL_LEQUAL);
    fill(r.trans_);
    if (!idx_.empty()) glDrawElements(GL_TRIANGLES, GLsizei(idx_.size()), GL_UNSIGNED_INT, nullptr);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
  }
  glDisable(GL_DEPTH_TEST);
  if (msaa_) {   // résolution : moyenne des échantillons -> image nette aux bords ; profondeur recopiée pour le post-traitement
    p_glBindFramebuffer(0x8CA8 /* READ */, msFbo_);
    p_glBindFramebuffer(0x8CA9 /* DRAW */, fbo_[0]);
    p_glBlitFramebuffer(0, 0, r.W_, r.H_, 0, 0, r.W_, r.H_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    p_glBlitFramebuffer(0, 0, r.W_, r.H_, 0, 0, r.W_, r.H_, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    p_glBindFramebuffer(K_FB, fbo_[0]);
  }
  int src = 0;
  p_glBindVertexArray(vaoFull_);
  if (r.post_) {
    // halo : parties claires réduites au quart, floutées deux fois (horizontal puis vertical)
    glViewport(0, 0, BW_, BH_);
    p_glBindFramebuffer(K_FB, bloomFbo_[0]);
    p_glUseProgram(progBright_);
    p_glUniform2f(p_glGetUniformLocation(progBright_, "uTexel"), 1.f / float(r.W_), 1.f / float(r.H_));
    p_glActiveTexture(K_TEX0 + 5); glBindTexture(GL_TEXTURE_2D, color_[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glUseProgram(progBlur_);
    const GLint uDir = p_glGetUniformLocation(progBlur_, "uDir");
    for (int it = 0; it < 2; it++) {
      const float w = 1.f + it;
      p_glBindFramebuffer(K_FB, bloomFbo_[1]); glBindTexture(GL_TEXTURE_2D, bloomTex_[0]);
      p_glUniform2f(uDir, w / float(BW_), 0.f); glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glBindFramebuffer(K_FB, bloomFbo_[0]); glBindTexture(GL_TEXTURE_2D, bloomTex_[1]);
      p_glUniform2f(uDir, 0.f, w / float(BH_)); glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    // composition dans la seconde image
    glViewport(0, 0, r.W_, r.H_);
    p_glBindFramebuffer(K_FB, fbo_[1]);
    p_glUseProgram(progPost_);
    float pm[9];   // monde -> caméra (M) en colonnes
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) pm[j * 3 + i] = float(r.M_[i][j]);
    const float pos[3] = {float(c.pos.x), float(c.pos.y), float(c.pos.z)};
    const float jump = std::fabs(pos[0] - prevPos_[0]) + std::fabs(pos[1] - prevPos_[1]) + std::fabs(pos[2] - prevPos_[2]);
    const bool motion = havePrev_ && jump < 3000.f;   // pas de flou après un saut de caméra (départ, vue changée)
    p_glUniform2f(p_glGetUniformLocation(progPost_, "uSize"), float(r.W_), float(r.H_));
    p_glUniform4f(p_glGetUniformLocation(progPost_, "uProj"), float(c.focal), float(c.focalY), float(c.cx), float(c.cy));
    p_glUniformMatrix3fv(p_glGetUniformLocation(progPost_, "uMt"), 1, GL_FALSE, mt);
    p_glUniform3f(p_glGetUniformLocation(progPost_, "uCamPos"), pos[0], pos[1], pos[2]);
    p_glUniformMatrix3fv(p_glGetUniformLocation(progPost_, "uPrevM"), 1, GL_FALSE, motion ? prevM_ : pm);
    p_glUniform3f(p_glGetUniformLocation(progPost_, "uPrevPos"), motion ? prevPos_[0] : pos[0], motion ? prevPos_[1] : pos[1], motion ? prevPos_[2] : pos[2]);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uMotion"), motion ? 1.f : 0.f);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uBloomK"), 0.4f);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uRain"), float(r.rain_));
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uSnow"), float(r.snow_));
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uBeam"), float((1 - day) * std::min(0.8, 0.1 + 0.5 * r.rain_ + 0.42 * r.mist_ + 0.7 * r.snow_)));
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uT"), float(r.skyT_));
    p_glUniform3f(p_glGetUniformLocation(progPost_, "uFogC"), fogRGB_[0], fogRGB_[1], fogRGB_[2]);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uAoK"), 0.7f);
    p_glUniform1i(p_glGetUniformLocation(progPost_, "uNLightsP"), nLight_);
    if (nLight_) p_glUniform4fv(p_glGetUniformLocation(progPost_, "uLightsP"), nLight_, lightV_);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uScatK"), scatK_);
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uFlareK"), 0.55f);
    p_glUniform3f(p_glGetUniformLocation(progPost_, "uMist"), float(r.mist_), float(r.mistY_), 900.f);
    p_glUniform3f(p_glGetUniformLocation(progPost_, "uFx"), float(r.fxSpeed_), float(r.fxShock_), float(r.fxBoost_));
    p_glUniform1f(p_glGetUniformLocation(progPost_, "uHeat"), float(smooth(8, 30, elevD) * (1 - r.rain_) * (1 - r.mist_) * (r.storm_ ? 0 : 1)));
    {   // soleil à l'écran (repère caméra : M x direction du soleil)
      const double sx = r.M_[0][0] * sunD[0] + r.M_[0][1] * sunD[1] + r.M_[0][2] * sunD[2];
      const double sy = r.M_[1][0] * sunD[0] + r.M_[1][1] * sunD[1] + r.M_[1][2] * sunD[2];
      const double sz = r.M_[2][0] * sunD[0] + r.M_[2][1] * sunD[1] + r.M_[2][2] * sunD[2];
      float k = 0, px = 0, py = 0;
      if (sz > 0.08 && r.sky_) {
        px = float(c.cx + c.focal * sx / sz); py = float(c.cy - c.focalY * sy / sz);
        const double ox = std::max(0.0, std::max(-double(px), double(px) - r.W_) / r.W_), oy = std::max(0.0, std::max(-double(py), double(py) - r.H_) / r.H_);
        k = float(smooth(0.08, 0.3, sz) * day * (1 - r.rain_) * std::clamp(1 - (ox + oy) * 2.5, 0.0, 1.0));
      }
      p_glUniform3f(p_glGetUniformLocation(progPost_, "uSunS"), px, py, k);
    }
    p_glActiveTexture(K_TEX0 + 5); glBindTexture(GL_TEXTURE_2D, color_[0]);
    p_glActiveTexture(K_TEX0 + 7); glBindTexture(GL_TEXTURE_2D, bloomTex_[0]);
    p_glActiveTexture(K_TEX0 + 8); glBindTexture(GL_TEXTURE_2D, depth_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glActiveTexture(K_TEX0 + 8); glBindTexture(GL_TEXTURE_2D, 0);   // la profondeur reste attachée à l'image 0
    std::memcpy(prevM_, pm, sizeof pm); std::memcpy(prevPos_, pos, sizeof pos); havePrev_ = true;
    src = 1;
  } else havePrev_ = false;
  if (r.aa_ && r.W_ >= 3 && r.H_ >= 3) {   // lissage dans l'autre image
    const int dst = 1 - src;
    p_glBindFramebuffer(K_FB, fbo_[dst]);
    p_glUseProgram(progFxaa_);
    p_glUniform2f(p_glGetUniformLocation(progFxaa_, "uSize"), float(r.W_), float(r.H_));
    p_glActiveTexture(K_TEX0 + 5); glBindTexture(GL_TEXTURE_2D, color_[src]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    src = dst;
  }
  // relecture : ligne 0 de l'image OpenGL = haut de l'écran (projection retournée), pixels ARGB
#ifdef __EMSCRIPTEN__
  {   // canaux rangés en BGRA dans l'autre image, puis relus en octets RGBA (seul format sûr en WebGL)
    const int dst = 1 - src;
    p_glBindFramebuffer(K_FB, fbo_[dst]);
    p_glUseProgram(progSwz_);
    p_glActiveTexture(K_TEX0 + 5); glBindTexture(GL_TEXTURE_2D, color_[src]);
    p_glBindVertexArray(vaoFull_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    src = dst;
  }
  p_glBindFramebuffer(K_FB, fbo_[src]);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, r.W_, r.H_, GL_RGBA, GL_UNSIGNED_BYTE, out);
#else
  p_glBindFramebuffer(K_FB, fbo_[src]);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, r.W_, r.H_, K_BGRA, K_REV, out);
#endif
  const bool good = glGetError() == GL_NO_ERROR;
  p_glBindFramebuffer(K_FB, 0);
  restore();
  if (!good) { failed_ = true; return false; }
  return true;
}

}  // namespace scr
