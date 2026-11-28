/* OpenGL 3.3 back end of the DS 3D engine. gx.c assembles the polygons (geometry engine, clipping, projection) exactly as for the software
   rasterizer and hands the triangles over here; the GPU does the rasterization with the DS pixel rules (see the fragment shader) into an
   off-screen target, and the result is read back as the same ARGB image the software path produces, so the 2D compositor, the screenshots
   and the headless mode do not change. The context lives on its own thread (created hidden, WGL): the guest threads that issue SWAP_BUFFERS
   only post a frame and wait for it. */
#include <windows.h>
#include <GL/gl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glr.h"
#include "pc_env.h"

#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_DRAW 0x88E0
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_RENDERBUFFER 0x8D41
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_DEPTH32F_STENCIL8 0x8CAD
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_MIRRORED_REPEAT 0x8370
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_BGRA 0x80E1
#define GL_RGBA8 0x8058
#define GL_DEPTH_COMPONENT32F_ 0x8CAC
#define GL_RGBA16F 0x881A
#define GL_RGBA32F 0x8814
#define GL_COLOR_ATTACHMENT1 0x8CE1
#define GL_COLOR_ATTACHMENT2 0x8CE2

typedef char GLchar_;
#define GLF(ret, name, args)                                                                                                               \
    typedef ret(APIENTRY *PFN_##name) args;                                                                                                \
    static PFN_##name name;
// clang-format off (one declaration per line: the macro takes no semicolon, which the formatter cannot lay out)
GLF(GLuint, glCreateShader, (GLenum))
GLF(void, glShaderSource, (GLuint, GLsizei, const GLchar_ *const *, const GLint *))
GLF(void, glCompileShader, (GLuint))
GLF(void, glGetShaderiv, (GLuint, GLenum, GLint *))
GLF(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar_ *))
GLF(GLuint, glCreateProgram, (void))
GLF(void, glAttachShader, (GLuint, GLuint))
GLF(void, glLinkProgram, (GLuint))
GLF(void, glUseProgram, (GLuint))
GLF(void, glGetProgramiv, (GLuint, GLenum, GLint *))
GLF(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar_ *))
GLF(GLint, glGetUniformLocation, (GLuint, const GLchar_ *))
GLF(void, glUniform1i, (GLint, GLint))
GLF(void, glUniform1f, (GLint, GLfloat))
GLF(void, glUniform2f, (GLint, GLfloat, GLfloat))
GLF(void, glUniform4fv, (GLint, GLsizei, const GLfloat *))
GLF(void, glUniform3fv, (GLint, GLsizei, const GLfloat *))
GLF(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))
GLF(void, glGenBuffers, (GLsizei, GLuint *))
GLF(void, glBindBuffer, (GLenum, GLuint))
GLF(void, glBufferData, (GLenum, ptrdiff_t, const void *, GLenum))
GLF(void, glGenVertexArrays, (GLsizei, GLuint *))
GLF(void, glBindVertexArray, (GLuint))
GLF(void, glEnableVertexAttribArray, (GLuint))
GLF(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))
GLF(void, glGenFramebuffers, (GLsizei, GLuint *))
GLF(void, glBindFramebuffer, (GLenum, GLuint))
GLF(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))
GLF(void, glGenRenderbuffers, (GLsizei, GLuint *))
GLF(void, glBindRenderbuffer, (GLenum, GLuint))
GLF(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))
GLF(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))
GLF(GLenum, glCheckFramebufferStatus, (GLenum))
GLF(void, glGenSamplers, (GLsizei, GLuint *))
GLF(void, glSamplerParameteri, (GLuint, GLenum, GLint))
GLF(void, glSamplerParameterf, (GLuint, GLenum, GLfloat))
GLF(void, glBindSampler, (GLuint, GLuint))
GLF(void, glActiveTexture, (GLenum))
GLF(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))
GLF(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *))
GLF(void, glDrawBuffers, (GLsizei, const GLenum *))
// clang-format on
typedef HGLRC(APIENTRY *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int *);

static const char *VS = "#version 330 core\n"
                        "layout(location=0) in vec4 aPos; layout(location=1) in vec3 aCol; layout(location=2) in vec2 aST; "
                        "layout(location=3) in vec3 aNrm; layout(location=4) in vec3 aView;\n"
                        "out vec3 vCol; out vec2 vST; out vec3 vNrm; out vec3 vView;\n"
                        "void main() { gl_Position = aPos; vCol = aCol; vST = aST; vNrm = aNrm; vView = aView; }\n";
/* the DS pixel rules: modulate = texture * (vertex colour + 1) / 32, decal blends the vertex colour in by the texel alpha; alpha 0 is not drawn,
   alpha 31 is opaque (written to the depth buffer), anything between blends over what is behind it */
static const char *FS =
    "#version 330 core\n"
    "in vec3 vCol; in vec2 vST; in vec3 vNrm; in vec3 vView; layout(location=0) out vec4 o; layout(location=1) out vec4 oPos; "
    "layout(location=2) out vec4 oNrm;\n"
    "uniform sampler2D uTex; uniform int uTextured, uPmode, uPass, uAtest, uAtref, uBlendOn; uniform float uPalpha; uniform vec2 uTexDim; "
    "uniform int uLit; uniform float uLight; uniform float uDeshine, uSpec; uniform int uPolyId; uniform sampler2D uPosId; uniform "
    "sampler2D uSunMap; uniform mat4 uSunVP; uniform float uShadow; uniform float uBaked; uniform vec3 uSunDir; uniform float "
    "uTexelWorld;\n"
    "void main() {\n"
    "  vec3 vc = uLit != 0 ? mix(vec3(31.0), vCol, uBaked) : vCol; vec3 c = vc / 31.0; float a = uPalpha / 31.0;\n"
    "  if (uTextured != 0) {\n"
    "    vec4 t = texture(uTex, vST / (16.0 * uTexDim));\n"
    "    if (uPmode == 1) c = t.rgb * t.a + c * (1.0 - t.a); else { c = t.rgb * (vc + 1.0) / 32.0; a = t.a * uPalpha / 31.0; }\n"
    "  }\n"
    "  if (uDeshine > 0.0 || uSpec != 0.0) {\n"
    "    vec3 n = normalize(vNrm); vec3 L = normalize(uSunDir); vec3 V = normalize(-vView);\n"
    "    float m = max(max(c.r, c.g), c.b), mn = min(min(c.r, c.g), c.b), sat = m > 0.0 ? (m - mn) / m : 0.0;\n"
    "    float w = smoothstep(0.40, 0.80, m) * clamp(1.0 - sat * 1.1, 0.0, 1.0) * uDeshine;\n"
    "    vec2 uv0 = vST / (16.0 * uTexDim); vec3 body = c; float bs = 0.0;\n"
    "    for (int i = 0; i < 8; i++) { float an = float(i) * 0.7853982; vec4 sm = texture(uTex, uv0 + vec2(cos(an), sin(an)) * 0.22); "
    "float mx = max(max(sm.r, sm.g), sm.b), mnn = min(min(sm.r, sm.g), sm.b); float sa = (mx - mnn) / max(mx, 0.001) * sm.a; if (sa > bs) "
    "{ bs = sa; body = sm.rgb * (vc + 1.0) / 32.0; } }\n"
    "    c = mix(c, body * (0.75 + 0.25 * m), w);\n"
    "    if (uSpec < 0.0) {\n"
    "      float lum = dot(c, vec3(0.30, 0.59, 0.11)); float hl = pow(max(dot(n, normalize(L + V)), 0.0), 18.0) * (-uSpec) * "
    "smoothstep(0.22, 0.65, lum);\n"
    "      c += mix(vec3(1.0), normalize(c + 0.05) * 1.3, 0.6) * hl;\n"
    "    } else {\n"
    "      float sp = pow(max(dot(n, normalize(L + V)), 0.0), 40.0) * uSpec;\n"
    "      c += vec3(0.85, 0.95, 1.0) * sp;\n"
    "    }\n"
    "    if (uSpec > 1.0) {\n"
    "      vec3 tint = normalize(vCol + 0.5); float rim = pow(1.0 - abs(dot(n, V)), 2.0);\n"
    "      c = mix(c, c * (vec3(0.6) + tint * 0.9), 0.8) + tint * (0.12 + rim * 0.7);\n"
    "    }\n"
    "  }\n"
    "  int ia = int(a * 31.0 + 0.5);\n"
    "  if (ia <= 0) discard;\n"
    "  if (uAtest != 0 && ia < uAtref) discard;\n"
    "  if (uPass == 0 && ia < 31) discard;\n"
    "  if (uPass == 2 && ia >= 31) discard;\n"
    "  if (uPass == 4 && int(texelFetch(uPosId, ivec2(gl_FragCoord.xy), 0).w + 0.5) == uPolyId + 1) discard;\n"
    "  if (uLit != 0) {\n"
    "    vec3 n = normalize(vNrm); vec3 L = normalize(uSunDir);\n"
    "    float d = clamp(dot(n, L), 0.0, 1.0), hemi = n.y * 0.5 + 0.5;\n"
    "    float lit = 0.40 + 0.60 * d;\n"
    "    vec3 tint = mix(vec3(1.06, 0.95, 0.84), vec3(0.90, 0.96, 1.10), hemi);\n"
    "    vec3 gain = mix(vec3(1.0), tint * (1.0 + 1.25 * (lit - 0.6)), uLight);\n"
    "    float cmx = max(max(c.r, c.g), c.b); gain = min(gain, vec3(max(1.0, 1.0 / max(cmx, 0.02))));\n"
    "    c *= gain;\n"
    "    if (uShadow > 0.0) {\n"
    "      vec4 ls = uSunVP * vec4(vView + n * (uTexelWorld * 2.0 * (1.0 - clamp(d, 0.0, 1.0)) + uTexelWorld), 1.0); vec3 sc = ls.xyz * "
    "0.5 + 0.5; float lit_ = 1.0;\n"
    "      if (sc.x > 0.0 && sc.x < 1.0 && sc.y > 0.0 && sc.y < 1.0 && sc.z < 1.0) {\n"
    "        vec2 ts = 1.0 / vec2(textureSize(uSunMap, 0)); float acc = 0.0;\n"
    "        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) acc += sc.z - (0.0005 + 0.0015 * (1.0 - clamp(d, 0.0, 1.0))) > "
    "texture(uSunMap, sc.xy + vec2(x, y) * ts).r ? 0.0 : 1.0;\n"
    "        lit_ = acc / 9.0;\n"
    "      }\n"
    "      c *= 1.0 - uShadow * (1.0 - lit_) * 0.42 * smoothstep(0.08, 0.45, d);\n"
    "    }\n"
    "  }\n"
    "  float af = (ia < 31 && uBlendOn != 0) ? float(ia) / 31.0 : 1.0;\n"
    "  if (uPolyId < 0) { af = clamp(a, 0.0, 1.0); c += (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - "
    "0.5) * (2.0 / 255.0); }\n"
    "  o = vec4(clamp(c, 0.0, 1.0) * af, af);\n"
    "  oPos = vec4(vView, float(uPolyId) + 1.0); oNrm = vec4(uLit != 0 ? normalize(vNrm) : vec3(0.0), uLit == 1 ? 1.0 : 0.0);\n"
    "}\n";

static const char *VS_SH = "#version 330 core\n"
                           "layout(location=2) in vec2 aST; layout(location=4) in vec3 aView; uniform mat4 uSunVP; out vec2 vST;\n"
                           "void main() { gl_Position = uSunVP * vec4(aView, 1.0); vST = aST; }\n";
/* depth only; texels that are (mostly) transparent do not cast: palm leaves, the prince's sprite card */
static const char *FS_SH =
    "#version 330 core\n"
    "in vec2 vST; uniform sampler2D uTex; uniform int uTextured, uPmode; uniform float uPalpha; uniform vec2 uTexDim;\n"
    "void main() {\n"
    "  float a = uPalpha / 31.0;\n"
    "  if (uTextured != 0) { vec4 t = texture(uTex, vST / (16.0 * uTexDim)); a = uPmode == 1 ? max(a, t.a) : t.a * a; }\n"
    "  if (a < 0.5) discard;\n"
    "}\n";

static const char *FS_FXAA =
    "#version 330 core\n"
    "uniform sampler2D uSrc; uniform vec2 uSize; out vec4 o;\n"
    "vec4 fetch(vec2 p) { return texture(uSrc, clamp(p, vec2(0.5), uSize - 0.5) / vec2(textureSize(uSrc, 0))); }\n"
    "float luma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a * 0.25; }\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  vec4 cM = fetch(p), cNW = fetch(p + vec2(-1.0, -1.0)), cNE = fetch(p + vec2(1.0, -1.0)), cSW = fetch(p + vec2(-1.0, 1.0)), cSE = "
    "fetch(p + vec2(1.0, 1.0));\n"
    "  float lM = luma(cM), lNW = luma(cNW), lNE = luma(cNE), lSW = luma(cSW), lSE = luma(cSE);\n"
    "  float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE))), lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));\n"
    "  if (lMax - lMin < max(0.03, lMax * 0.10)) { o = cM; return; }\n"
    "  vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));\n"
    "  float red = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0), rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + red);\n"
    "  dir = clamp(dir * rcp, vec2(-8.0), vec2(8.0));\n"
    "  vec4 a = 0.5 * (fetch(p + dir * (1.0 / 3.0 - 0.5)) + fetch(p + dir * (2.0 / 3.0 - 0.5)));\n"
    "  vec4 b = a * 0.5 + 0.25 * (fetch(p + dir * -0.5) + fetch(p + dir * 0.5));\n"
    "  float lB = luma(b);\n"
    "  o = (lB < lMin || lB > lMax) ? a : b;\n"
    "}\n";

static const char *VS_POST = "#version 330 core\nvoid main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = "
                             "vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
/* screen space ambient occlusion on the G-buffer of the opaque pass (view position + normal): hemisphere samples around each pixel, the radius is a constant number of
   screen pixels (so no knowledge of the scene scale is needed), range check against the depth difference, darkens creases and contact areas */
static const char *FS_AO =
    "#version 330 core\n"
    "uniform sampler2D uColor, uGPos, uGNrm; uniform mat4 uProj; uniform float uAO, uRadiusPx, uFocal; uniform int uDebug, uStep; uniform "
    "vec2 uSize; out vec4 o;\n"
    "float depthOf(vec3 p) { return p.x * uProj[0][3] + p.y * uProj[1][3] + p.z * uProj[2][3] + uProj[3][3]; }\n"
    "float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }\n"
    "void main() {\n"
    "  ivec2 ip = ivec2(gl_FragCoord.xy) * uStep; ivec2 sz = ivec2(uSize);\n"
    "  vec4 col = texelFetch(uColor, ip, 0); vec4 gn = texelFetch(uGNrm, ip, 0);\n"
    "  if (gn.w < 0.5 || uAO <= 0.0) { o = vec4(1.0, 0.0, 0.0, 1.0); return; }\n"
    "  vec3 P = texelFetch(uGPos, ip, 0).xyz, N = gn.xyz; float w0 = depthOf(P);\n"
    "  float R = uRadiusPx * w0 / uFocal;\n"
    "  vec3 T = normalize(abs(N.y) < 0.9 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0))), B = cross(N, T);\n"
    "  float rot = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853, occ = 0.0;\n"
    "  const int NS = 16;\n"
    "  for (int i = 0; i < NS; i++) {\n"
    "    float f = (float(i) + 0.5) / float(NS), a = rot + float(i) * 2.399963, r = 0.15 + 0.85 * f * f, h = sqrt(max(1.0 - f, 0.05));\n"
    "    vec3 S = P + (T * cos(a) * r + B * sin(a) * r + N * h * 0.7) * R;\n"
    "    vec4 c = vec4(S, 1.0); vec4 cl = vec4(dot(c, vec4(uProj[0][0], uProj[1][0], uProj[2][0], uProj[3][0])), dot(c, vec4(uProj[0][1], "
    "uProj[1][1], uProj[2][1], uProj[3][1])), 0.0, dot(c, vec4(uProj[0][3], uProj[1][3], uProj[2][3], uProj[3][3])));\n"
    "    if (cl.w <= 0.0) continue;\n"
    "    vec2 uv = vec2(cl.x / cl.w, -cl.y / cl.w) * 0.5 + 0.5; ivec2 q = ivec2(uv * vec2(sz));\n"
    "    if (q.x < 0 || q.y < 0 || q.x >= sz.x || q.y >= sz.y) continue;\n"
    "    vec4 gq = texelFetch(uGNrm, q, 0); if (gq.w < 0.5) continue;\n"
    "    float dq = depthOf(texelFetch(uGPos, q, 0).xyz), ds = cl.w;\n"
    "    if (dq < ds - 0.04 * R) occ += smoothstep(0.0, 1.0, R / max(abs(w0 - dq), 1e-4));\n"
    "  }\n"
    "  float ao = 1.0 - uAO * occ / float(NS) * 2.0;\n"
    "  o = vec4(clamp(ao, 0.0, 1.0), 0.0, 0.0, 1.0);\n"
    "}\n";

/* point lights (torches) as a screen space pass on the finished frame: colour is the albedo, the G-buffer gives position and normal; a short ray march through the G-buffer
   towards each light decides whether something stands in the way (so the light does not reach through pillars and walls) */
static const char *FS_PL =
    "#version 330 core\n"
    "uniform sampler2D uColor, uGPos, uGNrm; uniform mat4 uProj; uniform vec2 uSize; uniform int uNPL; uniform vec4 uPLp[8]; uniform vec3 "
    "uPLc[8]; out vec4 o;\n"
    "float depthOf(vec3 p) { return p.x * uProj[0][3] + p.y * uProj[1][3] + p.z * uProj[2][3] + uProj[3][3]; }\n"
    "void main() {\n"
    "  ivec2 ip = ivec2(gl_FragCoord.xy), sz = ivec2(uSize); vec4 col = texelFetch(uColor, ip, 0); vec4 gp = texelFetch(uGPos, ip, 0), gn "
    "= texelFetch(uGNrm, ip, 0);\n"
    "  if (gp.w < 0.5 || dot(gn.xyz, gn.xyz) < 0.25) { o = col; return; }\n"
    "  vec3 P = gp.xyz, N = normalize(gn.xyz); float add = 0.0; vec3 lc = vec3(0.0);\n"
    "  float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "  for (int i = 0; i < uNPL; i++) {\n"
    "    vec3 dl = uPLp[i].xyz - P; float dist = length(dl); float att = clamp(1.0 - dist / uPLp[i].w, 0.0, 1.0); if (att <= 0.0) "
    "continue; att = att * att * att * smoothstep(0.08 * uPLp[i].w, 0.38 * uPLp[i].w, dist);\n"
    "    float nd = max(dot(N, dl / max(dist, 1e-3)), 0.0); float face = 0.04 + 0.96 * smoothstep(0.0, 0.7, nd);\n"
    "    float occ = 0.0; const int NS = 12; float dP = depthOf(P);\n"
    "    for (int k = 0; k < NS; k++) {\n"
    "      float t = (float(k) + jit) / float(NS) * 0.92 + 0.04; vec3 S = P + dl * t;\n"
    "      vec4 c = vec4(S, 1.0); vec4 cl = vec4(dot(c, vec4(uProj[0][0], uProj[1][0], uProj[2][0], uProj[3][0])), dot(c, "
    "vec4(uProj[0][1], uProj[1][1], uProj[2][1], uProj[3][1])), 0.0, dot(c, vec4(uProj[0][3], uProj[1][3], uProj[2][3], uProj[3][3])));\n"
    "      if (cl.w <= 0.0) continue; vec2 uv = vec2(cl.x / cl.w, -cl.y / cl.w) * 0.5 + 0.5; ivec2 q = ivec2(uv * uSize); if (q.x < 0 || "
    "q.y < 0 || q.x >= sz.x || q.y >= sz.y) continue;\n"
    "      vec4 gq = texelFetch(uGPos, q, 0); if (gq.w < 0.5) continue;\n"
    "      if (depthOf(gq.xyz) < cl.w - (0.04 * dist + 0.01 * uPLp[i].w)) occ += 1.0;\n"
    "    }\n"
    "    float vis = 1.0 - smoothstep(0.0, 0.34, occ / float(NS));\n"
    "    lc += uPLc[i] * (att * face * vis);\n"
    "  }\n"
    "  o = vec4(col.rgb + (col.rgb * 1.3 + 0.03 * col.a) * lc, col.a);\n"
    "}\n";

static const char *FS_BLUR =
    "#version 330 core\n"
    "uniform sampler2D uColor, uAOTex, uGPos, uGNrm; uniform mat4 uProj; uniform int uDebug, uStep; out vec4 o;\n"
    "float depthOf(vec3 p) { return p.x * uProj[0][3] + p.y * uProj[1][3] + p.z * uProj[2][3] + uProj[3][3]; }\n"
    "void main() {\n"
    "  ivec2 ip = ivec2(gl_FragCoord.xy); vec4 col = texelFetch(uColor, ip, 0); vec4 gn = texelFetch(uGNrm, ip, 0);\n"
    "  if (gn.w < 0.5) { o = uDebug == 1 ? vec4(1.0, 0.0, 1.0, 1.0) : col; return; }\n"
    "  float d0 = depthOf(texelFetch(uGPos, ip, 0).xyz), sum = 0.0, wsum = 0.0;\n"
    "  for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {\n"
    "    ivec2 q = ip + ivec2(x, y); vec4 gq = texelFetch(uGNrm, q, 0); if (gq.w < 0.5) continue;\n"
    "    float dq = depthOf(texelFetch(uGPos, q, 0).xyz);\n"
    "    float w = exp(-abs(dq - d0) / (0.03 * d0)) * max(dot(gq.xyz, gn.xyz), 0.0);\n"
    "    sum += texelFetch(uAOTex, q / uStep, 0).r * w; wsum += w;\n"
    "  }\n"
    "  float ao = wsum > 0.0 ? sum / wsum : 1.0;\n"
    "  o = uDebug == 1 ? vec4(vec3(ao), 1.0) : vec4(col.rgb * ao, col.a);\n"
    "}\n";

/* ---- texture table (shared between the callers and the GL thread; a frame is rendered while the caller waits, so no locking is needed) ---- */
typedef struct {
    uint64_t key;
    int w, h;
    uint8_t *pix;
    const HdTex *hd;
    GLuint gl;
    unsigned last;
} GTex;
static GTex *gt;
static int ngt, capgt;
static int *slots;
static int nslots = 16384;
static unsigned frame_no;
#define MAX_TEXTURES 6000

static int slot_of(uint64_t key) {
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    int i = (int)(h >> 50) & (nslots - 1);
    while (slots[i] >= 0 && gt[slots[i]].key != key)
        i = (i + 1) & (nslots - 1);
    return i;
}
int glr_tex_find(uint64_t key) {
    if (!slots)
        return -1;
    int s = slots[slot_of(key)];
    if (s >= 0)
        gt[s].last = frame_no;
    return s;
}
static int tex_new(uint64_t key) {
    if (!slots) {
        slots = (int *)malloc(sizeof(int) * nslots);
        memset(slots, 0xff, sizeof(int) * nslots);
    }
    if (ngt == capgt) {
        capgt = capgt ? capgt * 2 : 512;
        gt = (GTex *)realloc(gt, sizeof(GTex) * capgt);
    }
    int id = ngt++;
    memset(&gt[id], 0, sizeof(GTex));
    gt[id].key = key;
    gt[id].last = frame_no;
    slots[slot_of(key)] = id;
    return id;
}
int glr_tex_add(uint64_t key, int w, int h, const uint8_t *rgba) {
    int id = tex_new(key);
    gt[id].w = w;
    gt[id].h = h;
    gt[id].pix = (uint8_t *)malloc((size_t)w * h * 4);
    memcpy(gt[id].pix, rgba, (size_t)w * h * 4);
    return id;
}
int glr_tex_add_hd(uint64_t key, const HdTex *hd) {
    int id = tex_new(key);
    gt[id].hd = hd;
    gt[id].w = hd->lw[0];
    gt[id].h = hd->lh[0];
    return id;
}

/* ---- the GL thread ---- */
static pthread_t th;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c_job = PTHREAD_COND_INITIALIZER, c_done = PTHREAD_COND_INITIALIZER;
static const GlrFrame *job;
static int job_ok, state; /* state: 0 not started, 1 ready, -1 failed */
static GLuint dead[MAX_TEXTURES + 16];
static int ndead; /* GL textures of forgotten table entries, deleted on the GL thread */
static GLuint prog_pl;
static GLuint prog, vao, vbo, fbo, fbo_tex, fbo_depth, samplers[18], fbo_pos, fbo_nrm, prog_ao, prog_blur, vao_empty, fbo2, fbo2_tex, fbo3,
    fbo3_tex;
static int fbo_w, fbo_h;
static GLuint prog_fxaa, smp_lin;
static GLint fx_src, fx_size;
static GLuint prog_sh, fbo_sh, tex_sh, smp_sh;
static GLint sh_vp, sh_tex, sh_textured, sh_pmode, sh_palpha, sh_texdim, u_sunmap, u_sunvp, u_shadow;
enum { SHADOW_RES = 2048 };
static GLint ao_step, bl_step;
static GLint pl_color, pl_gpos, pl_gnrm, pl_proj, pl_size, pl_n, pl_p, pl_c, u_texelworld, u_sundir, u_baked, u_pid, u_posid, bl_color,
    bl_ao, bl_gpos, bl_gnrm, bl_proj, bl_debug, u_deshine, u_spec, ao_size, ao_debug, ao_color, ao_gpos, ao_gnrm, ao_proj, ao_strength,
    ao_radius, ao_focal;
static GLint u_lit, u_light, u_tex, u_textured, u_pmode, u_pass, u_atest, u_atref, u_blend, u_palpha, u_texdim;
static size_t vbo_cap;

static int compile(const char *vs, const char *fs) {
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    GLint ok;
    char log[2048];
    glShaderSource(v, 1, &vs, 0);
    glCompileShader(v);
    glGetShaderiv(v, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(v, sizeof log, 0, log);
        fprintf(stderr, "[glr] vertex shader: %s\n", log);
        return 0;
    }
    glShaderSource(f, 1, &fs, 0);
    glCompileShader(f);
    glGetShaderiv(f, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(f, sizeof log, 0, log);
        fprintf(stderr, "[glr] fragment shader: %s\n", log);
        return 0;
    }
    GLuint pr = glCreateProgram();
    glAttachShader(pr, v);
    glAttachShader(pr, f);
    glLinkProgram(pr);
    glGetProgramiv(pr, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(pr, sizeof log, 0, log);
        fprintf(stderr, "[glr] link: %s\n", log);
        return 0;
    }
    return (int)pr;
}

static void upload_pending(void) {
    if (ndead) {
        glDeleteTextures(ndead, dead);
        ndead = 0;
    }
    for (int i = 0; i < ngt; i++) {
        GTex *t = &gt[i];
        if (t->gl)
            continue;
        if (!t->pix && !t->hd)
            continue;
        glGenTextures(1, &t->gl);
        glBindTexture(GL_TEXTURE_2D, t->gl);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (t->hd) {
            const HdTex *h = t->hd;
            for (int l = 0; l < h->nlev; l++)
                glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, h->lw[l], h->lh[l], 0, GL_RGBA, GL_UNSIGNED_BYTE, h->lv[l]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, h->nlev - 1);
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->w, t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, t->pix);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            free(t->pix);
            t->pix = 0;
        }
    }
}

#include <time.h>
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static void draw_frame(const GlrFrame *f) {
    static int perf = -1;
    static double a_draw, a_read, a_conv;
    static int n_p;
    double t_a = now_ms();
    if (perf < 0)
        perf = pc_env->perf != 0;
    upload_pending();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, f->w, f->h);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glClearColor(f->clear[0] * f->clear[3], f->clear[1] * f->clear[3], f->clear[2] * f->clear[3], f->clear[3]);
    glClearDepth(f->clear_depth);
    {
        static const GLenum a0[1] = {GL_COLOR_ATTACHMENT0}, a12[2] = {GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
        glStencilMask(0xff);
        glClearStencil(0);
        glDrawBuffers(1, a0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glDrawBuffers(2, a12);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glUseProgram(prog);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    size_t need = (size_t)f->nv * sizeof(GlrVtx);
    glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)need, f->v, GL_STREAM_DRAW);
    (void)vbo_cap;
    if (f->shadow > 0) { /* sun shadow map: opaque geometry (and alpha tested cards) from the sun */
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_sh);
        glViewport(0, 0, SHADOW_RES, SHADOW_RES);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
        glDisable(GL_STENCIL_TEST);
        glClearDepth(1.0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(2.0f, 4.0f);
        glUseProgram(prog_sh);
        glUniformMatrix4fv(sh_vp, 1, GL_FALSE, f->sun_vp);
        glUniform1i(sh_tex, 0);
        glActiveTexture(GL_TEXTURE0);
        for (int i = 0; i < f->nb; i++) {
            const GlrBatch *b = &f->b[i];
            if (b->pass != 0 && b->pass != 2)
                continue;
            glUniform1f(sh_palpha, b->palpha);
            glUniform1i(sh_pmode, b->pmode);
            if (b->tex >= 0 && gt[b->tex].gl) {
                GTex *t = &gt[b->tex];
                glBindTexture(GL_TEXTURE_2D, t->gl);
                int ws = (b->wf & 1) ? ((b->wf & 4) ? 2 : 1) : 0, wt = (b->wf & 2) ? ((b->wf & 8) ? 2 : 1) : 0;
                glBindSampler(0, samplers[ws * 3 + wt]); /* the point sampled variants: the alpha test must not be blurred */
                glUniform1i(sh_textured, 1);
                glUniform2f(sh_texdim, (float)b->tw, (float)b->th);
            } else
                glUniform1i(sh_textured, 0);
            glDrawArrays(GL_TRIANGLES, b->first, b->count);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, f->w, f->h);
        glUseProgram(prog);
        glActiveTexture(GL_TEXTURE0 + 5);
        glBindSampler(5, smp_sh);
        glBindTexture(GL_TEXTURE_2D, tex_sh);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(u_sunmap, 5);
        glUniformMatrix4fv(u_sunvp, 1, GL_FALSE, f->sun_vp);
    }
    glUniform1f(u_shadow, f->shadow);
    glUniform1f(u_baked, f->baked);
    glUniform1f(u_texelworld, f->sun_texel);
    glUniform3f(u_sundir, f->sun_dir[0], f->sun_dir[1], f->sun_dir[2]);
    glUniform1i(u_tex, 0);
    glUniform1i(u_posid, 4);
    glUniform1i(u_atest, f->atest);
    glUniform1i(u_atref, f->atref);
    glUniform1i(u_blend, f->blend);
    glUniform1f(u_light, f->light);
    glActiveTexture(GL_TEXTURE0);
    int last_pass = -1, last_dw = -1, last_eq = -1;
    for (int i = 0; i < f->nb; i++) {
        const GlrBatch *b = &f->b[i];
        if (b->pass !=
            last_pass) { /* shadow volumes: pass 3 = mask polygons (stencil bit 7 where the volume is behind a surface), pass 4 = the shadow itself */
            int in34 = b->pass == 3 || b->pass == 4, was34 = last_pass == 3 || last_pass == 4;
            if (was34 && (!in34 || (last_pass == 4 && b->pass == 3))) {
                glStencilMask(0xff);
                glClear(GL_STENCIL_BUFFER_BIT);
            }
            if (was34 && !in34) {
                glDisable(GL_STENCIL_TEST);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            }
            if (b->pass == 3) {
                glEnable(GL_STENCIL_TEST);
                glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                glStencilMask(0x80);
                glStencilFunc(GL_ALWAYS, 0x80, 0x80);
                if (pc_env->shadowpassmode)
                    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
                else if (pc_env->shadowalways)
                    glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
                else
                    glStencilOp(GL_KEEP, GL_REPLACE, GL_KEEP);
            }
            if (b->pass == 4 && pc_env->shadownodepth) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_DEPTH_TEST);
            } else if (b->pass == 4 && pc_env->shadownostencil) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glDisable(GL_STENCIL_TEST);
            } else if (b->pass == 4) {
                glEnable(GL_STENCIL_TEST);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glStencilMask(0);
                glStencilFunc(GL_EQUAL, 0x80, 0x80);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glActiveTexture(GL_TEXTURE0 + 4);
                glBindSampler(4, 0);
                glBindTexture(GL_TEXTURE_2D, fbo_pos);
                glActiveTexture(GL_TEXTURE0);
            }
            {
                static const GLenum all3[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2},
                                    one[1] = {GL_COLOR_ATTACHMENT0};
                if (b->pass == 0)
                    glDrawBuffers(3, all3);
                else
                    glDrawBuffers(1, one);
            }
            if (b->pass == 0)
                glDisable(GL_BLEND);
            else {
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            }
            last_pass = b->pass;
        }
        int dw = b->pass == 2 ? 0 : b->depth_write;
        if (dw != last_dw) {
            glDepthMask(dw ? GL_TRUE : GL_FALSE);
            last_dw = dw;
        }
        if (b->depth_eq != last_eq) {
            glDepthFunc(b->depth_eq ? GL_LEQUAL : GL_LESS);
            last_eq = b->depth_eq;
        }
        glUniform1i(u_pass, b->pass);
        glUniform1i(u_pid, b->pid);
        glUniform1i(u_lit, b->lit);
        glUniform1f(u_deshine, b->deshine);
        glUniform1f(u_spec, b->spec);
        glUniform1f(u_palpha, b->palpha);
        glUniform1i(u_pmode, b->pmode);
        if (b->tex >= 0 && gt[b->tex].gl) {
            GTex *t = &gt[b->tex];
            glBindTexture(GL_TEXTURE_2D, t->gl);
            int ws = (b->wf & 1) ? ((b->wf & 4) ? 2 : 1) : 0, wt = (b->wf & 2) ? ((b->wf & 8) ? 2 : 1) : 0;
            glBindSampler(0, samplers[ws * 3 + wt + (t->hd ? 9 : 0)]);
            glUniform1i(u_textured, 1);
            glUniform2f(u_texdim, (float)b->tw, (float)b->th);
        } else
            glUniform1i(u_textured, 0);
        if (b->pid == -1) {
            glDisable(GL_DEPTH_TEST);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        }
        if (b->pid == -2 || b->pid == -3)
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        /* torch halo: additive, depth tested (pillars in front hide it) */ /* gem halo: additive, over everything */
        glDrawArrays(GL_TRIANGLES, b->first, b->count);
        if (b->pid == -1 || b->pid == -2 || b->pid == -3) {
            glEnable(GL_DEPTH_TEST);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }
    }
    if (last_pass == 3 || last_pass == 4) {
        glStencilMask(0xff);
        glClear(GL_STENCIL_BUFFER_BIT);
        glDisable(GL_STENCIL_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    if (f->ao > 0) { /* ambient occlusion: second target = colour * occlusion */
        static const GLenum a0b[1] = {GL_COLOR_ATTACHMENT0};
        glBindFramebuffer(GL_FRAMEBUFFER, fbo2);
        {
            static const GLenum a0[1] = {GL_COLOR_ATTACHMENT0};
            glDrawBuffers(1, a0);
        }
        int ao_st =
            f->h >= 576
                ? 2
                : 1; /* from 3x up the occlusion is computed at half the size (the blur pass upsamples it, guided by depth and normal) */
        glViewport(0, 0, f->w / ao_st, f->h / ao_st);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDepthMask(GL_FALSE);
        glUseProgram(prog_ao);
        glUniform1i(ao_step, ao_st);
        glBindVertexArray(vao_empty);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glBindTexture(GL_TEXTURE_2D, fbo_tex);
        glActiveTexture(GL_TEXTURE0 + 1);
        glBindSampler(1, 0);
        glBindTexture(GL_TEXTURE_2D, fbo_pos);
        glActiveTexture(GL_TEXTURE0 + 2);
        glBindSampler(2, 0);
        glBindTexture(GL_TEXTURE_2D, fbo_nrm);
        glUniform1i(ao_color, 0);
        glUniform1i(ao_gpos, 1);
        glUniform1i(ao_gnrm, 2);
        glUniformMatrix4fv(ao_proj, 1, GL_FALSE, f->proj);
        glUniform1f(ao_strength, f->ao);
        glUniform1f(ao_radius, f->ao_radius);
        glUniform1i(ao_debug, pc_env->aodebug ? 1 : 0);
        glUniform2f(ao_size, (float)f->w, (float)f->h);
        glUniform1f(ao_focal, 0.5f * (float)f->h * f->proj[5]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo3);
        glDrawBuffers(1, a0b);
        glUseProgram(prog_blur);
        glUniform1i(bl_step, ao_st);
        glViewport(0, 0, f->w, f->h);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, fbo_tex);
        glActiveTexture(GL_TEXTURE0 + 3);
        glBindSampler(3, 0);
        glBindTexture(GL_TEXTURE_2D, fbo2_tex);
        glUniform1i(bl_color, 0);
        glUniform1i(bl_gpos, 1);
        glUniform1i(bl_gnrm, 2);
        glUniform1i(bl_ao, 3);
        glUniformMatrix4fv(bl_proj, 1, GL_FALSE, f->proj);
        glUniform1i(bl_debug, pc_env->aodebug ? 1 : 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glActiveTexture(GL_TEXTURE0);
    } else
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    GLuint cur_tex = f->ao > 0 ? fbo3_tex : fbo_tex, cur_fbo = f->ao > 0 ? fbo3 : fbo;
    if (f->npl > 0) { /* point lights: cur -> fbo2 */
        static const GLenum a0[1] = {GL_COLOR_ATTACHMENT0};
        glBindFramebuffer(GL_FRAMEBUFFER, fbo2);
        glDrawBuffers(1, a0);
        glViewport(0, 0, f->w, f->h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_STENCIL_TEST);
        glDepthMask(GL_FALSE);
        glUseProgram(prog_pl);
        glBindVertexArray(vao_empty);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glBindTexture(GL_TEXTURE_2D, cur_tex);
        glActiveTexture(GL_TEXTURE0 + 1);
        glBindSampler(1, 0);
        glBindTexture(GL_TEXTURE_2D, fbo_pos);
        glActiveTexture(GL_TEXTURE0 + 2);
        glBindSampler(2, 0);
        glBindTexture(GL_TEXTURE_2D, fbo_nrm);
        glUniform1i(pl_color, 0);
        glUniform1i(pl_gpos, 1);
        glUniform1i(pl_gnrm, 2);
        glUniformMatrix4fv(pl_proj, 1, GL_FALSE, f->proj);
        glUniform2f(pl_size, (float)f->w, (float)f->h);
        glUniform1i(pl_n, f->npl);
        glUniform4fv(pl_p, f->npl, &f->pl_pos[0][0]);
        glUniform3fv(pl_c, f->npl, &f->pl_col[0][0]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glActiveTexture(GL_TEXTURE0);
        cur_tex = fbo2_tex;
        cur_fbo = fbo2;
    }
    if (f->aa) { /* FXAA on the finished frame (colour and alpha, premultiplied): smooths the silhouettes against the backdrop as well */
        GLuint src = cur_tex;
        {
            static const GLenum a0[1] = {GL_COLOR_ATTACHMENT0};
            glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo == fbo2 ? fbo3 : fbo2);
            glDrawBuffers(1, a0);
        }
        glViewport(0, 0, f->w, f->h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_STENCIL_TEST);
        glDepthMask(GL_FALSE);
        glUseProgram(prog_fxaa);
        glBindVertexArray(vao_empty);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, smp_lin);
        glBindTexture(GL_TEXTURE_2D, src);
        glUniform1i(fx_src, 0);
        glUniform2f(fx_size, (float)f->w, (float)f->h);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindSampler(0, 0);
    }
    {
        static const GLenum a0[1] = {GL_COLOR_ATTACHMENT0};
        glDrawBuffers(1, a0);
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    double t_b = now_ms();
    glReadPixels(0, 0, f->w, f->h, GL_BGRA, GL_UNSIGNED_BYTE, f->out);
    double t_c = now_ms();
    for (int i = 0, n = f->w * f->h; i < n; i++) { /* premultiplied -> straight alpha (what the software path stores) */
        uint32_t c = f->out[i], a = c >> 24;
        if (a == 255 || a == 0)
            continue;
        uint32_t r = ((c >> 16) & 255) * 255 / a, g = ((c >> 8) & 255) * 255 / a, bl = (c & 255) * 255 / a;
        if (r > 255)
            r = 255;
        if (g > 255)
            g = 255;
        if (bl > 255)
            bl = 255;
        f->out[i] = (a << 24) | (r << 16) | (g << 8) | bl;
    }
    if (perf) {
        double t_d = now_ms();
        a_draw += t_b - t_a;
        a_read += t_c - t_b;
        a_conv += t_d - t_c;
        if (++n_p == 60) {
            fprintf(stderr, "[perf] glr: draw submit %.2f ms, readback %.2f ms, convert %.2f ms (%dx%d)\n", a_draw / n_p, a_read / n_p,
                    a_conv / n_p, f->w, f->h);
            a_draw = a_read = a_conv = 0;
            n_p = 0;
        }
    }
}

static int setup_gl(void) {
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(0);
    wc.lpszClassName = "TFK_GLR";
    RegisterClassA(&wc);
    HWND wnd = CreateWindowExA(0, "TFK_GLR", "glr", WS_OVERLAPPED, 0, 0, 16, 16, 0, 0, wc.hInstance, 0);
    if (!wnd)
        return 0;
    HDC dc = GetDC(wnd);
    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    int pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || !SetPixelFormat(dc, pf, &pfd))
        return 0;
    HGLRC tmp = wglCreateContext(dc);
    if (!tmp || !wglMakeCurrent(dc, tmp))
        return 0;
    PFN_wglCreateContextAttribsARB cca = (PFN_wglCreateContextAttribsARB)(void *)wglGetProcAddress("wglCreateContextAttribsARB");
    HGLRC ctx = tmp;
    if (cca) {
        int attr[] = {0x2091, 3, 0x2092, 3, 0x9126, 1, 0};
        HGLRC c2 = cca(dc, 0, attr);
        if (c2) {
            wglMakeCurrent(0, 0);
            wglDeleteContext(tmp);
            wglMakeCurrent(dc, c2);
            ctx = c2;
        }
    }
    (void)ctx;
    const char *ver = (const char *)glGetString(GL_VERSION), *ren = (const char *)glGetString(GL_RENDERER);
    int major = 0, minor = 0;
    if (ver)
        sscanf(ver, "%d.%d", &major, &minor);
    if (pc_env->glinfo)
        fprintf(stderr, "[glr] %s | %s\n", ver ? ver : "?", ren ? ren : "?");
    if (major < 3 || (major == 3 && minor < 3) || (ren && strstr(ren, "GDI Generic")))
        return 0;
#define LOAD(n)                                                                                                                            \
    do {                                                                                                                                   \
        n = (PFN_##n)(void *)wglGetProcAddress(#n);                                                                                        \
        if (!n) {                                                                                                                          \
            fprintf(stderr, "[glr] missing " #n "\n");                                                                                     \
            return 0;                                                                                                                      \
        }                                                                                                                                  \
    } while (0)
    LOAD(glCreateShader);
    LOAD(glShaderSource);
    LOAD(glCompileShader);
    LOAD(glGetShaderiv);
    LOAD(glGetShaderInfoLog);
    LOAD(glCreateProgram);
    LOAD(glAttachShader);
    LOAD(glLinkProgram);
    LOAD(glUseProgram);
    LOAD(glGetProgramiv);
    LOAD(glGetProgramInfoLog);
    LOAD(glGetUniformLocation);
    LOAD(glUniform1i);
    LOAD(glUniform1f);
    LOAD(glUniform2f);
    LOAD(glUniform3f);
    LOAD(glUniform4fv);
    LOAD(glUniform3fv);
    LOAD(glGenBuffers);
    LOAD(glBindBuffer);
    LOAD(glBufferData);
    LOAD(glGenVertexArrays);
    LOAD(glBindVertexArray);
    LOAD(glEnableVertexAttribArray);
    LOAD(glVertexAttribPointer);
    LOAD(glGenFramebuffers);
    LOAD(glBindFramebuffer);
    LOAD(glFramebufferTexture2D);
    LOAD(glGenRenderbuffers);
    LOAD(glBindRenderbuffer);
    LOAD(glRenderbufferStorage);
    LOAD(glFramebufferRenderbuffer);
    LOAD(glCheckFramebufferStatus);
    LOAD(glGenSamplers);
    LOAD(glSamplerParameteri);
    LOAD(glSamplerParameterf);
    LOAD(glBindSampler);
    LOAD(glActiveTexture);
    LOAD(glBlendFuncSeparate);
    LOAD(glUniformMatrix4fv);
    LOAD(glDrawBuffers);
    if (!(prog = (GLuint)compile(VS, FS)))
        return 0;
    if (!(prog_sh = (GLuint)compile(VS_SH, FS_SH)))
        return 0;
    sh_vp = glGetUniformLocation(prog_sh, "uSunVP");
    sh_tex = glGetUniformLocation(prog_sh, "uTex");
    sh_textured = glGetUniformLocation(prog_sh, "uTextured");
    sh_pmode = glGetUniformLocation(prog_sh, "uPmode");
    sh_palpha = glGetUniformLocation(prog_sh, "uPalpha");
    sh_texdim = glGetUniformLocation(prog_sh, "uTexDim");
    if (!(prog_fxaa = (GLuint)compile(VS_POST, FS_FXAA)))
        return 0;
    fx_src = glGetUniformLocation(prog_fxaa, "uSrc");
    fx_size = glGetUniformLocation(prog_fxaa, "uSize");
    if (!(prog_pl = (GLuint)compile(VS_POST, FS_PL)))
        return 0;
    pl_color = glGetUniformLocation(prog_pl, "uColor");
    pl_gpos = glGetUniformLocation(prog_pl, "uGPos");
    pl_gnrm = glGetUniformLocation(prog_pl, "uGNrm");
    pl_proj = glGetUniformLocation(prog_pl, "uProj");
    pl_size = glGetUniformLocation(prog_pl, "uSize");
    pl_n = glGetUniformLocation(prog_pl, "uNPL");
    pl_p = glGetUniformLocation(prog_pl, "uPLp[0]");
    pl_c = glGetUniformLocation(prog_pl, "uPLc[0]");
    if (!(prog_ao = (GLuint)compile(VS_POST, FS_AO)))
        return 0;
    ao_color = glGetUniformLocation(prog_ao, "uColor");
    ao_gpos = glGetUniformLocation(prog_ao, "uGPos");
    ao_gnrm = glGetUniformLocation(prog_ao, "uGNrm");
    ao_proj = glGetUniformLocation(prog_ao, "uProj");
    if (!(prog_blur = (GLuint)compile(VS_POST, FS_BLUR)))
        return 0;
    bl_color = glGetUniformLocation(prog_blur, "uColor");
    bl_ao = glGetUniformLocation(prog_blur, "uAOTex");
    bl_gpos = glGetUniformLocation(prog_blur, "uGPos");
    bl_gnrm = glGetUniformLocation(prog_blur, "uGNrm");
    bl_proj = glGetUniformLocation(prog_blur, "uProj");
    bl_debug = glGetUniformLocation(prog_blur, "uDebug");
    ao_strength = glGetUniformLocation(prog_ao, "uAO");
    ao_radius = glGetUniformLocation(prog_ao, "uRadiusPx");
    ao_focal = glGetUniformLocation(prog_ao, "uFocal");
    ao_debug = glGetUniformLocation(prog_ao, "uDebug");
    ao_size = glGetUniformLocation(prog_ao, "uSize");
    ao_step = glGetUniformLocation(prog_ao, "uStep");
    bl_step = glGetUniformLocation(prog_blur, "uStep");
    u_tex = glGetUniformLocation(prog, "uTex");
    u_textured = glGetUniformLocation(prog, "uTextured");
    u_pmode = glGetUniformLocation(prog, "uPmode");
    u_pass = glGetUniformLocation(prog, "uPass");
    u_atest = glGetUniformLocation(prog, "uAtest");
    u_atref = glGetUniformLocation(prog, "uAtref");
    u_blend = glGetUniformLocation(prog, "uBlendOn");
    u_palpha = glGetUniformLocation(prog, "uPalpha");
    u_texdim = glGetUniformLocation(prog, "uTexDim");
    u_lit = glGetUniformLocation(prog, "uLit");
    u_light = glGetUniformLocation(prog, "uLight");
    u_deshine = glGetUniformLocation(prog, "uDeshine");
    u_pid = glGetUniformLocation(prog, "uPolyId");
    u_baked = glGetUniformLocation(prog, "uBaked");
    u_sundir = glGetUniformLocation(prog, "uSunDir");
    u_texelworld = glGetUniformLocation(prog, "uTexelWorld");
    u_sunmap = glGetUniformLocation(prog, "uSunMap");
    u_sunvp = glGetUniformLocation(prog, "uSunVP");
    u_shadow = glGetUniformLocation(prog, "uShadow");
    u_posid = glGetUniformLocation(prog, "uPosId");
    u_spec = glGetUniformLocation(prog, "uSpec");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(GlrVtx), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GlrVtx), (void *)(4 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GlrVtx), (void *)(7 * sizeof(float)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(GlrVtx), (void *)(9 * sizeof(float)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, sizeof(GlrVtx), (void *)(12 * sizeof(float)));
    glGenVertexArrays(1, &vao_empty);
    fbo_w = 342 * 4;
    fbo_h = 192 * 4;
    glGenTextures(1, &fbo_tex);
    glBindTexture(GL_TEXTURE_2D, fbo_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbo_w, fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &fbo_pos);
    glBindTexture(GL_TEXTURE_2D, fbo_pos);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, fbo_w, fbo_h, 0, GL_RGBA, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &fbo_nrm);
    glBindTexture(GL_TEXTURE_2D, fbo_nrm);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, fbo_w, fbo_h, 0, GL_RGBA, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &fbo2_tex);
    glBindTexture(GL_TEXTURE_2D, fbo2_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbo_w, fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &fbo3_tex);
    glBindTexture(GL_TEXTURE_2D, fbo3_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbo_w, fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo3);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo3);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo3_tex, 0);
    glGenFramebuffers(1, &fbo2);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo2);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo2_tex, 0);
    glGenRenderbuffers(1, &fbo_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, fbo_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH32F_STENCIL8, fbo_w, fbo_h);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fbo_depth);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, fbo_pos, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, fbo_nrm, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[glr] framebuffer incomplete\n");
        return 0;
    }
    glGenTextures(1, &tex_sh);
    glBindTexture(GL_TEXTURE_2D, tex_sh);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, SHADOW_RES, SHADOW_RES, 0, GL_DEPTH_COMPONENT, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo_sh);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_sh);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex_sh, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[glr] shadow framebuffer incomplete");
        return 0;
    }
    glGenSamplers(1, &smp_lin);
    glSamplerParameteri(smp_lin, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(smp_lin, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(smp_lin, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(smp_lin, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenSamplers(1, &smp_sh);
    glSamplerParameteri(smp_sh, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(smp_sh, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(smp_sh, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(smp_sh, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenSamplers(18, samplers);
    static const GLint wrap[3] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT};
    for (int hd = 0; hd < 2; hd++)
        for (int s = 0; s < 3; s++)
            for (int t = 0; t < 3; t++) {
                GLuint sm = samplers[hd * 9 + s * 3 + t];
                glSamplerParameteri(sm, GL_TEXTURE_WRAP_S, wrap[s]);
                glSamplerParameteri(sm, GL_TEXTURE_WRAP_T, wrap[t]);
                glSamplerParameteri(sm, GL_TEXTURE_MAG_FILTER, hd ? GL_LINEAR : GL_NEAREST);
                glSamplerParameteri(sm, GL_TEXTURE_MIN_FILTER, hd ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST);
                if (hd)
                    glSamplerParameterf(sm, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
            }
    return 1;
}

static void *gl_thread(void *arg) {
    (void)arg;
    int ok = setup_gl();
    pthread_mutex_lock(&mx);
    state = ok ? 1 : -1;
    pthread_cond_broadcast(&c_done);
    while (ok) {
        while (!job)
            pthread_cond_wait(&c_job, &mx);
        draw_frame(job);
        job = 0;
        job_ok = 1;
        pthread_cond_broadcast(&c_done);
    }
    pthread_mutex_unlock(&mx);
    return 0;
}

int glr_init(void) {
    pthread_mutex_lock(&mx);
    if (state == 0) {
        state = 2;
        pthread_create(&th, 0, gl_thread, 0);
    }
    while (state == 2)
        pthread_cond_wait(&c_done, &mx);
    int ok = state == 1;
    pthread_mutex_unlock(&mx);
    return ok;
}

void glr_begin_frame(void) {
    frame_no++;
    if (ngt > MAX_TEXTURES) { /* too many: forget the textures not used for a while (their GL objects are leaked on purpose: rare) */
        for (int i = 0; i < ngt && ndead < MAX_TEXTURES + 16; i++)
            if (gt[i].gl)
                dead[ndead++] = gt[i].gl;
            else
                free(gt[i].pix);
        for (int i = 0; i < nslots; i++)
            slots[i] = -1;
        ngt = 0; /* ids of the previous frame are dead: the caller looks everything up again */
    }
}

int glr_render(const GlrFrame *f) {
    pthread_mutex_lock(&mx);
    if (state != 1) {
        pthread_mutex_unlock(&mx);
        return 0;
    }
    job = f;
    job_ok = 0;
    pthread_cond_signal(&c_job);
    while (job || !job_ok)
        pthread_cond_wait(&c_done, &mx);
    pthread_mutex_unlock(&mx);
    return 1;
}
