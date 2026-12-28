/**
 * @file MenuCharacterPreview.cpp
 * @brief GLES3 implementation of the studio character stage.
 *
 * <p>See MenuCharacterPreview.hpp for the contract. The implementation keeps one persistent set of
 * GL objects (program, VAO/VBO, FBO, depth renderbuffer, colour texture) built lazily on first use.
 * Every frame the current draw state is saved, the scene is rendered into the FBO, and the state is
 * restored so ImGui's own pass is unaffected. Any failure tears the objects down and returns 0.
 */

#include "pl/menu/MenuCharacterPreview.hpp"

#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include <GLES3/gl3.h>

#include "pl/Logger.hpp"

namespace pl::menu::preview {
namespace {

// The offscreen stage size. A little taller than wide so the figure reads as a character.
constexpr int kWidth = 256;
constexpr int kHeight = 320;
constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------------------------
// Minimal column-major 4x4 matrix helpers (GL convention), kept local so this file has no
// dependency on the cosmetics math module.
// ---------------------------------------------------------------------------------------------

struct Mat4 {
  float m[16];
};

Mat4 Identity() {
  Mat4 r{};
  r.m[0] = 1.0f; r.m[5] = 1.0f; r.m[10] = 1.0f; r.m[15] = 1.0f;
  return r;
}

Mat4 Multiply(const Mat4 &a, const Mat4 &b) {
  Mat4 r{};
  for (int c = 0; c < 4; ++c) {
    for (int row = 0; row < 4; ++row) {
      float sum = 0.0f;
      for (int k = 0; k < 4; ++k) sum += a.m[k * 4 + row] * b.m[c * 4 + k];
      r.m[c * 4 + row] = sum;
    }
  }
  return r;
}

Mat4 Perspective(float fovY, float aspect, float znear, float zfar) {
  Mat4 r{};
  const float f = 1.0f / std::tan(fovY * 0.5f);
  r.m[0] = f / aspect;
  r.m[5] = f;
  r.m[10] = (zfar + znear) / (znear - zfar);
  r.m[11] = -1.0f;
  r.m[14] = (2.0f * zfar * znear) / (znear - zfar);
  return r;
}

Mat4 LookAt(float ex, float ey, float ez, float tx, float ty, float tz, float ux, float uy, float uz) {
  float f[3] = {tx - ex, ty - ey, tz - ez};
  float fLen = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
  if (fLen < 1e-6f) return Identity();
  f[0] /= fLen; f[1] /= fLen; f[2] /= fLen;
  float s[3] = {f[1] * uz - f[2] * uy, f[2] * ux - f[0] * uz, f[0] * uy - f[1] * ux};
  float sLen = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
  if (sLen < 1e-6f) return Identity();
  s[0] /= sLen; s[1] /= sLen; s[2] /= sLen;
  float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
  Mat4 r = Identity();
  r.m[0] = s[0]; r.m[1] = u[0]; r.m[2] = -f[0];
  r.m[4] = s[1]; r.m[5] = u[1]; r.m[6] = -f[1];
  r.m[8] = s[2]; r.m[9] = u[2]; r.m[10] = -f[2];
  r.m[12] = -(s[0] * ex + s[1] * ey + s[2] * ez);
  r.m[13] = -(u[0] * ex + u[1] * ey + u[2] * ez);
  r.m[14] = f[0] * ex + f[1] * ey + f[2] * ez;
  return r;
}

// ---------------------------------------------------------------------------------------------
// The character: axis-aligned boxes, one colour each, a flag marking the cape rows.
// ---------------------------------------------------------------------------------------------

struct Part {
  float cx, cy, cz;      // box centre
  float sx, sy, sz;      // box size
  unsigned char r, g, b; // solid colour
  bool cape;             // participates in the cape wave
};

// Feet on the floor (y = 0), head at y = 1.78. Torso teal, legs blue, cape caramel - the client's
// colours, no skin texture needed for a preview.
constexpr Part kParts[] = {
    {0.00f, 1.62f, 0.00f, 0.32f, 0.32f, 0.32f, 200, 155, 124, false}, // head
    {0.00f, 1.08f, 0.00f, 0.40f, 0.60f, 0.22f, 0, 160, 160, false},   // torso
    {-0.27f, 1.08f, 0.00f, 0.10f, 0.58f, 0.12f, 0, 160, 160, false},  // left arm
    {0.27f, 1.08f, 0.00f, 0.10f, 0.58f, 0.12f, 0, 160, 160, false},   // right arm
    {-0.12f, 0.30f, 0.00f, 0.14f, 0.60f, 0.14f, 70, 70, 160, false},  // left leg
    {0.12f, 0.30f, 0.00f, 0.14f, 0.60f, 0.14f, 70, 70, 160, false},   // right leg
    {0.00f, 1.14f, -0.18f, 0.34f, 0.56f, 0.05f, 245, 167, 66, true},  // cape
};

// Each face is 4 corners (unit cube, centred on the origin) plus its outward normal.
struct Face {
  float corners[12];
  float nx, ny, nz;
};

constexpr Face kFaces[] = {
    {{-0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0.5f}, 0, 0, 1},      // front
    {{0.5f, -0.5f, -0.5f, -0.5f, -0.5f, -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f}, 0, 0, -1},   // back
    {{-0.5f, -0.5f, -0.5f, -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, -0.5f}, -1, 0, 0},  // left
    {{0.5f, -0.5f, 0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0.5f, 0.5f}, 1, 0, 0},      // right
    {{-0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, -0.5f, -0.5f, 0.5f, -0.5f}, 0, 1, 0},      // top
    {{-0.5f, -0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f}, 0, -1, 0},  // bottom
};

// Vertex stride: pos(3f) normal(3f) colour(4ub) cape(1f) = 32 bytes.
constexpr int kStride = 12 + 12 + 4 + 4;
constexpr int kPartCount = static_cast<int>(sizeof(kParts) / sizeof(kParts[0]));
constexpr int kFaceCount = static_cast<int>(sizeof(kFaces) / sizeof(kFaces[0]));
constexpr int kVertexCount = kPartCount * kFaceCount * 4;
// 6 indices per face.
constexpr int kIndexCount = kPartCount * kFaceCount * 6;

// ---------------------------------------------------------------------------------------------
// Persistent GL state. Guards with an "attempted" flag so a failure is a hard stop, never a retry.
// ---------------------------------------------------------------------------------------------

struct GlesObjects {
  unsigned int program = 0;
  unsigned int vao = 0;
  unsigned int vbo = 0;
  unsigned int ebo = 0;
  unsigned int fbo = 0;
  unsigned int depthRbo = 0;
  unsigned int colourTex = 0;
  std::uint8_t vertexData[kVertexCount * kStride] = {};
  std::uint16_t indexData[kIndexCount] = {};
  bool built = false;
  bool attempted = false;
};

GlesObjects g_gl;
const char *g_lastFailure = nullptr;

const char *VertexShader() {
  return "#version 100\n"
         "attribute vec3 a_pos;\n"
         "attribute vec3 a_normal;\n"
         "attribute vec4 a_color;\n"
         "attribute float a_cape;\n"
         "uniform mat4 u_mvp;\n"
         "uniform vec3 u_lightDir;\n"
         "uniform float u_ambient;\n"
         "uniform float u_time;\n"
         "varying vec4 v_color;\n"
         "void main() {\n"
         "  vec3 p = a_pos;\n"
         "  if (a_cape > 0.5) {\n"
         "    float w = sin(u_time * 5.0 + a_normal.y * 6.0) * 0.14;\n"
         "    p.x += w;\n"
         "    p.z -= abs(w) * 0.4;\n"
         "  }\n"
         "  float diff = abs(dot(normalize(a_normal), -u_lightDir));\n"
         "  v_color = vec4(min(1.0, u_ambient + diff) * a_color.rgb, a_color.a);\n"
         "  gl_Position = u_mvp * vec4(p, 1.0);\n"
         "}\n";
}

const char *FragmentShader() {
  return "#version 100\n"
         "precision mediump float;\n"
         "varying vec4 v_color;\n"
         "void main() {\n"
         "  gl_FragColor = v_color;\n"
         "}\n";
}

void BuildMesh() {
  std::uint8_t *v = g_gl.vertexData;
  std::uint16_t *idx = g_gl.indexData;
  std::uint16_t base = 0;
  for (const Part &part : kParts) {
    for (const Face &face : kFaces) {
      for (int i = 0; i < 4; ++i) {
        const float lx = face.corners[i * 3 + 0];
        const float ly = face.corners[i * 3 + 1];
        const float lz = face.corners[i * 3 + 2];
        const float px = part.cx + part.sx * lx;
        const float py = part.cy + part.sy * ly;
        const float pz = part.cz + part.sz * lz;
        float *pf = reinterpret_cast<float *>(v);
        pf[0] = px; pf[1] = py; pf[2] = pz;
        pf[3] = face.nx; pf[4] = face.ny; pf[5] = face.nz;
        v[24] = part.r; v[25] = part.g; v[26] = part.b; v[27] = 255;
        v[28] = part.cape ? 1 : 0;
        v += kStride;
      }
      // Two triangles per face.
      idx[0] = base + 0; idx[1] = base + 1; idx[2] = base + 2;
      idx[3] = base + 0; idx[4] = base + 2; idx[5] = base + 3;
      idx += 6;
      base += 4;
    }
  }
}

unsigned int CompileShader(GLenum type, const char *source) {
  unsigned int shader = glCreateShader(type);
  if (shader == 0) return 0;
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[512];
    GLsizei len = 0;
    glGetShaderInfoLog(shader, sizeof(log), &len, log);
    plRuntimeLogger.error("Menu preview: shader compile failed: {}",
                          len > 0 ? log : "no log");
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

bool BuildProgram() {
  const unsigned int vs = CompileShader(GL_VERTEX_SHADER, VertexShader());
  const unsigned int fs = CompileShader(GL_FRAGMENT_SHADER, FragmentShader());
  if (vs == 0 || fs == 0) {
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    return false;
  }
  const unsigned int program = glCreateProgram();
  if (program == 0) {
    glDeleteShader(vs);
    glDeleteShader(fs);
    return false;
  }
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glBindAttribLocation(program, 0, "a_pos");
  glBindAttribLocation(program, 1, "a_normal");
  glBindAttribLocation(program, 2, "a_color");
  glBindAttribLocation(program, 3, "a_cape");
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[512];
    GLsizei len = 0;
    glGetProgramInfoLog(program, sizeof(log), &len, log);
    plRuntimeLogger.error("Menu preview: program link failed: {}",
                          len > 0 ? log : "no log");
    glDeleteProgram(program);
    return false;
  }
  g_gl.program = program;
  return true;
}

void TearDown() {
  if (g_gl.program) glDeleteProgram(g_gl.program);
  if (g_gl.vao) glDeleteVertexArrays(1, &g_gl.vao);
  if (g_gl.vbo) glDeleteBuffers(1, &g_gl.vbo);
  if (g_gl.ebo) glDeleteBuffers(1, &g_gl.ebo);
  if (g_gl.fbo) glDeleteFramebuffers(1, &g_gl.fbo);
  if (g_gl.depthRbo) glDeleteRenderbuffers(1, &g_gl.depthRbo);
  if (g_gl.colourTex) glDeleteTextures(1, &g_gl.colourTex);
  g_gl = GlesObjects{};
  g_gl.attempted = true;
  if (g_lastFailure == nullptr) g_lastFailure = "preview resources torn down";
}

bool EnsureBuilt() {
  if (g_gl.built) return true;
  if (g_gl.attempted) return false;
  g_gl.attempted = true;

  const GLubyte *version = glGetString(GL_VERSION);
  if (version == nullptr) {
    plRuntimeLogger.error("Menu preview: no GL version reported; preview disabled");
    return false;
  }
  // The stage needs GLES3 (VAOs and renderbuffers). Fail closed on anything less.
  const std::string v(reinterpret_cast<const char *>(version));
  if (v.find("OpenGL ES 3.") == std::string::npos) {
    plRuntimeLogger.error("Menu preview: needs GLES3; got {}", v);
    return false;
  }

  BuildMesh();

  glGenTextures(1, &g_gl.colourTex);
  glBindTexture(GL_TEXTURE_2D, g_gl.colourTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glGenRenderbuffers(1, &g_gl.depthRbo);
  glBindRenderbuffer(GL_RENDERBUFFER, g_gl.depthRbo);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, kWidth, kHeight);

  glGenFramebuffers(1, &g_gl.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, g_gl.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_gl.colourTex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_gl.depthRbo);

  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    plRuntimeLogger.error("Menu preview: framebuffer incomplete: 0x{:x}",
                          static_cast<unsigned int>(status));
    g_lastFailure = "framebuffer incomplete";
    TearDown();
    return false;
  }

  if (!BuildProgram()) {
    g_lastFailure = "program build failed";
    TearDown();
    return false;
  }

  glGenVertexArrays(1, &g_gl.vao);
  glBindVertexArray(g_gl.vao);
  glGenBuffers(1, &g_gl.vbo);
  glBindBuffer(GL_ARRAY_BUFFER, g_gl.vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(g_gl.vertexData), g_gl.vertexData, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, reinterpret_cast<const void *>(0));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, kStride, reinterpret_cast<const void *>(12));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, kStride, reinterpret_cast<const void *>(24));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, kStride, reinterpret_cast<const void *>(28));
  glGenBuffers(1, &g_gl.ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gl.ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(g_gl.indexData), g_gl.indexData, GL_STATIC_DRAW);
  glBindVertexArray(0);

  g_gl.built = true;
  g_lastFailure = nullptr;
  return true;
}

float TimeSeconds() {
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::duration<float>>(now).count();
}

} // namespace

unsigned int RenderStudioCharacter(float yawDeg, float pitchDeg, float zoom) {
  if (!EnsureBuilt()) {
    if (g_lastFailure != nullptr && !g_gl.built) {
      plRuntimeLogger.warn("Menu preview: unavailable: {}", g_lastFailure);
      g_lastFailure = nullptr; // log once per failure episode, not every frame
    }
    return 0;
  }

  // Save the state ImGui's pass depends on.
  GLint prevFbo = 0, prevViewport[4] = {0}, prevProgram = 0, prevVao = 0;
  GLint prevArrayBuffer = 0, prevElementBuffer = 0, prevActiveTexture = 0, prevTexture2D = 0;
  GLboolean prevDepth = GL_FALSE, prevBlend = GL_FALSE, prevCull = GL_FALSE, prevScissor = GL_FALSE;
  GLint prevSrcBlend = 0, prevDstBlend = 0;
  GLfloat prevClearColor[4] = {0};
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
  glGetIntegerv(GL_VIEWPORT, prevViewport);
  glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArrayBuffer);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &prevElementBuffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTexture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTexture2D);
  glGetBooleanv(GL_DEPTH_TEST, &prevDepth);
  glGetBooleanv(GL_BLEND, &prevBlend);
  glGetBooleanv(GL_CULL_FACE, &prevCull);
  glGetBooleanv(GL_SCISSOR_TEST, &prevScissor);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &prevSrcBlend);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &prevDstBlend);
  glGetFloatv(GL_COLOR_CLEAR_VALUE, prevClearColor);

  const float clampZoom = zoom <= 0.01f ? 1.0f : zoom;
  const double yaw = yawDeg * kPi / 180.0;
  const double pitch = pitchDeg * kPi / 180.0;
  const double dist = 2.7 / clampZoom;
  const float cx = 0.0f, cy = 0.92f, cz = 0.0f;
  const float ex = static_cast<float>(cx + dist * std::cos(pitch) * std::sin(yaw));
  const float ey = static_cast<float>(cy + dist * std::sin(pitch));
  const float ez = static_cast<float>(cz + dist * std::cos(pitch) * std::cos(yaw));

  const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
  const Mat4 view = LookAt(ex, ey, ez, cx, cy, cz, 0, 1, 0);
  const Mat4 proj = Perspective(32.0f * static_cast<float>(kPi) / 180.0f, aspect, 0.1f, 20.0f);
  const Mat4 mvp = Multiply(proj, view);
  // Light comes from upper-right-front, the lantern-y UI accent.
  const float lx = -0.5f, ly = 0.9f, lz = 0.35f;
  const float lLen = std::sqrt(lx * lx + ly * ly + lz * lz);
  const float lightDir[3] = {lx / lLen, ly / lLen, lz / lLen};

  const GLboolean depthWasEnabled = glIsEnabled(GL_DEPTH_TEST);
  const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);

  glBindFramebuffer(GL_FRAMEBUFFER, g_gl.fbo);
  glViewport(0, 0, kWidth, kHeight);
  glClearColor(0.012f, 0.020f, 0.035f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  glUseProgram(g_gl.program);
  glUniformMatrix4fv(glGetUniformLocation(g_gl.program, "u_mvp"), 1, GL_FALSE, mvp.m);
  glUniform3fv(glGetUniformLocation(g_gl.program, "u_lightDir"), 1, lightDir);
  glUniform1f(glGetUniformLocation(g_gl.program, "u_ambient"), 0.28f);
  glUniform1f(glGetUniformLocation(g_gl.program, "u_time"), TimeSeconds());

  glBindVertexArray(g_gl.vao);
  glDrawElements(GL_TRIANGLES, kIndexCount, GL_UNSIGNED_SHORT, nullptr);

  // Restore the state ImGui's pass depends on.
  glBindVertexArray(0);
  glUseProgram(static_cast<GLuint>(prevProgram));
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
  glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
  if (depthWasEnabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
  if (blendWasEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
  glBlendFunc(static_cast<GLenum>(prevSrcBlend), static_cast<GLenum>(prevDstBlend));
  if (prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
  if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTexture2D));
  glActiveTexture(static_cast<GLenum>(prevActiveTexture));
  glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuffer));
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(prevElementBuffer));
  glBindVertexArray(static_cast<GLuint>(prevVao));
  glClearColor(prevClearColor[0], prevClearColor[1], prevClearColor[2], prevClearColor[3]);

  return g_gl.colourTex;
}

} // namespace pl::menu::preview