#include <chrono>
// vrkey alpha player: OpenXR + GLES3 on the PICO 4.
//
// Design follows what the probe measured on the device: OpenXR 1.1 instance,
// GLES via XR_KHR_opengl_es_enable, PRIMARY_STEREO at 1440x1584 per eye, and
// ALPHA_BLEND environment blending - so keyed video composites over
// passthrough directly, with the shader's premultiplied-alpha output.
//
// The video arrives as a SurfaceTexture (external OES) fed by ExoPlayer on the
// Java side; the fragment shader is the web player's, unchanged in substance.

#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <cmath>
#include <cstring>
#include <cstdio>
#include <unistd.h>
#include <map>
#include <string>
#include <vector>

#define TAG "vrkey"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)
#define XRC(expr, what) do { XrResult _r = (expr); if (XR_FAILED(_r)) { \
        LOGE("%s failed: %d", what, (int)_r); return false; } } while (0)

// ---------------------------------------------------------------- shaders

static const char *VS = R"(#version 100
attribute vec2 p;
varying vec2 vP;
void main(){ vP = p; gl_Position = vec4(p, 0.0, 1.0); }
)";

// Ported from web/app.js. Only the sampler type, the SurfaceTexture transform
// and the test pattern are new; the keying maths is the same code.
static const char *FS = R"(#version 100
#extension GL_OES_EGL_image_external : require
precision highp float;
varying vec2 vP;
uniform samplerExternalOES uTex;
uniform mat4  uInvVP;
uniform mat4  uTexM;
uniform float uZoom;
uniform vec3  uKey;
uniform float uTol, uFea, uEro, uDes, uAA, uFill;
uniform vec2  uTexel;
uniform int   uProj, uStereo, uEye, uOut, uKeyChan, uKeyOn, uMode, uTest, uVideoOn;
uniform float uDim;
uniform int   uFlipV;
const float PI = 3.14159265;

vec3 samp(vec2 uv){ return texture2D(uTex, (uTexM * vec4(uv, 0.0, 1.0)).xy).rgb; }

vec3 rayDir(){
  vec4 a = uInvVP * vec4(vP, -1.0, 1.0);
  vec4 b = uInvVP * vec4(vP,  1.0, 1.0);
  return normalize(b.xyz / b.w - a.xyz / a.w);
}

bool mapUV(vec3 d, out vec2 uv){
  if (uProj == 3){ uv = vP * 0.5 + 0.5; }
  else if (uProj == 0){
    if (d.z > 0.0) return false;
    float th = acos(clamp(-d.z, -1.0, 1.0));
    if (th > PI * 0.5) return false;
    vec2 dirxy = vec2(d.x, d.y);
    float l = length(dirxy);
    vec2 n = l > 1e-5 ? dirxy / l : vec2(0.0);
    uv = 0.5 + 0.5 * (th / (PI * 0.5)) * n;
  } else {
    float span = (uProj == 1) ? PI : 2.0 * PI;
    float lon = atan(d.x, -d.z);
    if (uProj == 1 && abs(lon) > PI * 0.5) return false;
    uv.x = lon / span + 0.5;
    uv.y = acos(clamp(d.y, -1.0, 1.0)) / PI;
  }
  /* The two projections disagree about which way is up. Equirect gives
     uv.y = 0 for straight up, fisheye gives 1, and the external texture puts
     the frame's top at v = 1 (uTexM carries no Y flip on this runtime). So
     equirect needs the flip and fisheye must not have it - sharing one flip
     line is what made every 180x180 file play upside down. uFlipV inverts
     whatever that works out to, for a file that disagrees. */
  bool flip = (uProj != 0);
  if (uFlipV == 1) flip = !flip;
  if (flip) uv.y = 1.0 - uv.y;
  float e = float(uEye);
  if (uStereo == 0){ uv.x = uv.x * 0.5 + e * 0.5; }
  else if (uStereo == 1){ uv.y = uv.y * 0.5 + e * 0.5; }
  return true;
}

float matte(vec2 uv){
  vec3 c = samp(uv) * 255.0;
  if (uMode == 1) return 1.0 - smoothstep(uTol, uTol + uFea + 0.001, c.b - max(c.r, c.g));
  if (uMode == 2) return 1.0 - smoothstep(uTol, uTol + uFea + 0.001, c.g - max(c.r, c.b));
  if (uMode == 3) return smoothstep(uTol, uTol + uFea + 0.001, max(max(c.r, c.g), c.b));
  return smoothstep(uTol, uTol + uFea + 0.001, distance(c, uKey));
}

float matteAA(vec2 uv){
  if (uAA <= 0.0) return matte(uv);
  vec2 o = uTexel * uAA;
  float a = matte(uv) * 2.0;
  a += matte(uv + vec2( o.x * 0.5,  o.y * 0.25));
  a += matte(uv + vec2(-o.x * 0.5, -o.y * 0.25));
  a += matte(uv + vec2( o.x * 0.25, -o.y * 0.5));
  a += matte(uv + vec2(-o.x * 0.25,  o.y * 0.5));
  a += matte(uv + vec2( o.x,  o.y)) * 0.5;
  a += matte(uv + vec2(-o.x, -o.y)) * 0.5;
  a += matte(uv + vec2( o.x, -o.y)) * 0.5;
  a += matte(uv + vec2(-o.x,  o.y)) * 0.5;
  return a / 8.0;
}

float holeFill(vec2 uv, float a){
  if (uFill <= 0.0 || a > 0.9) return a;
  float r = uFill;
  float d = r * 0.7071;
  float acc = matte(uv + vec2( r, 0.0)) + matte(uv + vec2(-r, 0.0))
            + matte(uv + vec2(0.0,  r)) + matte(uv + vec2(0.0, -r))
            + matte(uv + vec2( d,  d)) + matte(uv + vec2(-d,  d))
            + matte(uv + vec2( d, -d)) + matte(uv + vec2(-d, -d));
  acc /= 8.0;
  return max(a, smoothstep(0.62, 0.95, acc));
}

void main(){
  vec3 d = rayDir();

  // menu-only frames still render this layer so the laser has somewhere to go;
  // uDim darkens the room by adding alpha over black, which is the only lever
  // an ALPHA_BLEND layer has over passthrough brightness
  if (uVideoOn == 0 && uTest == 0){ gl_FragColor = vec4(0.0, 0.0, 0.0, uDim); return; }

  if (uTest == 1){
    // alignment/compositing check: coloured bands that only make sense if the
    // projection and per-eye offset are right, over transparent passthrough
    float lon = atan(d.x, -d.z), lat = asin(clamp(d.y, -1.0, 1.0));
    float g = step(0.0, sin(lon * 12.0)) * step(0.0, sin(lat * 12.0));
    vec3 c = vec3(uEye == 0 ? 1.0 : 0.0, g, uEye == 1 ? 1.0 : 0.0);
    float a = (abs(lon) < PI * 0.5) ? 0.85 : 0.0;
    gl_FragColor = vec4(c * a, a);
    return;
  }

  vec2 uv;
  if (uProj != 3){
    float th = acos(clamp(-d.z, -1.0, 1.0));
    vec2 lat = vec2(d.x, d.y);
    float l = length(lat);
    if (l > 1e-5){
      float th2 = clamp(th / uZoom, 0.0, PI);
      d = vec3(normalize(lat) * sin(th2), -cos(th2));
    }
  }
  if (!mapUV(d, uv)) { gl_FragColor = vec4(0.0); return; }
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) { gl_FragColor = vec4(0.0); return; }

  if (uKeyOn == 0){ gl_FragColor = vec4(samp(uv), 1.0); return; }

  float a = matteAA(uv);
  a = holeFill(uv, a);
  if (uEro > 0.0) a = smoothstep(uEro * 0.17, 1.0, a);

  vec3 c = samp(uv);
  if (uDes > 0.0){
    float lim;
    if (uKeyChan == 2)      { lim = max(c.r, c.g); c.b = mix(c.b, min(c.b, lim), uDes); }
    else if (uKeyChan == 1) { lim = max(c.r, c.b); c.g = mix(c.g, min(c.g, lim), uDes); }
    else                    { lim = max(c.g, c.b); c.r = mix(c.r, min(c.r, lim), uDes); }
  }

  if (uOut == 1) gl_FragColor = vec4(c * a, 1.0);
  else           gl_FragColor = vec4(c * a, a);
}
)";

// ------------------------------------------------------------- laser

/* A 160px copy of the left eye's central 70%, read back to the CPU. The
   keying parameters cannot be guessed from the file: they have to be
   measured off a real decoded frame, and this is the cheapest way to get
   one out of an external-OES texture. */
static const char *ANA_VS = R"(
attribute vec2 aP;
varying vec2 vUV;
uniform vec4 uCrop;                 // x0, y0, w, h in source uv
void main(){
  vUV = uCrop.xy + (aP * 0.5 + 0.5) * uCrop.zw;
  gl_Position = vec4(aP, 0.0, 1.0);
}
)";

static const char *ANA_FS = R"(
#extension GL_OES_EGL_image_external : require
precision highp float;
varying vec2 vUV;
uniform samplerExternalOES uTex;
uniform mat4 uTexM;
void main(){
  vec2 t = (uTexM * vec4(vUV, 0.0, 1.0)).xy;
  gl_FragColor = vec4(texture2D(uTex, t).rgb, 1.0);
}
)";

static const char *LASER_VS = R"(#version 100
attribute vec3 p;
uniform mat4 uMVP;
void main(){ gl_Position = uMVP * vec4(p, 1.0); }
)";

static const char *LASER_FS = R"(#version 100
precision mediump float;
uniform vec4 uCol;
void main(){ gl_FragColor = vec4(uCol.rgb * uCol.a, uCol.a); }
)";

// ------------------------------------------------------------------ maths

struct M4 { float m[16]; };   // column-major, like GL

static M4 projectionFromFov(const XrFovf &f, float zn, float zf) {
    const float l = std::tan(f.angleLeft), r = std::tan(f.angleRight);
    const float d = std::tan(f.angleDown), u = std::tan(f.angleUp);
    const float w = r - l, h = u - d;
    M4 p{};
    p.m[0] = 2 / w;  p.m[5] = 2 / h;
    p.m[8] = (r + l) / w;  p.m[9] = (u + d) / h;
    p.m[10] = -(zf + zn) / (zf - zn);  p.m[11] = -1;
    p.m[14] = -(2 * zf * zn) / (zf - zn);
    return p;
}

static M4 poseToWorld(const XrPosef &p) {       // camera -> world
    const float x = p.orientation.x, y = p.orientation.y, z = p.orientation.z, w = p.orientation.w;
    M4 m{};
    m.m[0] = 1 - 2 * (y * y + z * z); m.m[1] = 2 * (x * y + z * w);     m.m[2] = 2 * (x * z - y * w);
    m.m[4] = 2 * (x * y - z * w);     m.m[5] = 1 - 2 * (x * x + z * z); m.m[6] = 2 * (y * z + x * w);
    m.m[8] = 2 * (x * z + y * w);     m.m[9] = 2 * (y * z - x * w);     m.m[10] = 1 - 2 * (x * x + y * y);
    m.m[12] = p.position.x; m.m[13] = p.position.y; m.m[14] = p.position.z; m.m[15] = 1;
    return m;
}

static M4 mul(const M4 &a, const M4 &b) {
    M4 o{};
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + r] * b.m[c * 4 + k];
            o.m[c * 4 + r] = s;
        }
    return o;
}

// general inverse: cheaper to be obviously correct twice a frame than to
// hand-derive the analytic inverse of an asymmetric projection
static M4 inverse(const M4 &in) {
    const float *m = in.m;
    float inv[16];
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    M4 o{};
    if (det == 0) { o.m[0] = o.m[5] = o.m[10] = o.m[15] = 1; return o; }
    det = 1.0f / det;
    for (int i = 0; i < 16; i++) o.m[i] = inv[i] * det;
    return o;
}

// ------------------------------------------------------------------- app

struct Swap {
    XrSwapchain handle = XR_NULL_HANDLE;
    uint32_t w = 0, h = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
};

struct Detection;

struct Config {
    float des = 0.05f;
    float dim = 0.04f;
    float mode = 0;
    float tol = 12.0f;
    float fea = 26.0f;
    float fill = 0.0f;
    float erode = 0.0f;
    float spill = 0.0f;
    float rotation = 0.0f;
    float zoom = 0.0f;
    float position[3] = {0,0,0};
    float scale = 1.0f;
    float volume = 1.0f;
    float speed = 1.0f;
};

struct App {
    JavaVM *vm = nullptr;
    jobject activity = nullptr;
    jmethodID midTexReady = nullptr, midUpdateTex = nullptr;
    jfloatArray texMat = nullptr;

    std::map<std::string, std::string> cfg;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    XrEnvironmentBlendMode blend = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    bool running = false, quit = false;
    std::vector<Swap> swaps;
    std::vector<XrViewConfigurationView> viewCfgs;

    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLContext ctx = EGL_NO_CONTEXT;
    EGLSurface surf = EGL_NO_SURFACE;
    EGLConfig  eglCfg = nullptr;

    GLuint prog = 0, vbo = 0, fbo = 0, tex = 0;
    GLuint laserProg = 0, laserVbo = 0;
    GLint laserMVP = -1, laserCol = -1;
    std::map<std::string, GLint> u;

    // UI panel: an Android Surface the compositor shows as a quad layer, so the
    // menu is a real Android view tree instead of a hand-rolled font atlas.
    XrSwapchain panelSwap = XR_NULL_HANDLE;
    int panelW = 1600, panelH = 1000;
    float panelMetres = 1.30f, panelDist = 1.70f;
    bool panelVisible = true;
    XrPosef panelAnchor{};
    Config config = {};
    float zoom = 0.0f;
    bool scrubbing = false;

    bool anchored = false;
    jmethodID midPanelSurface = nullptr, midPanelTouch = nullptr, midCursor = nullptr;
    jmethodID midScroll = nullptr;
    jmethodID midBack = nullptr;
    jmethodID midDetected = nullptr;
    jmethodID midAButton = nullptr;
    jmethodID midStopVideo = nullptr;

    // controller
    XrActionSet actionSet = XR_NULL_HANDLE;
    XrAction aimAction = XR_NULL_HANDLE, selectAction = XR_NULL_HANDLE;
    XrAction stickAction = XR_NULL_HANDLE;
    XrAction backAction = XR_NULL_HANDLE;
    XrAction aButtonAction = XR_NULL_HANDLE;
    XrAction gripAction = XR_NULL_HANDLE;
    XrAction triggerAction = XR_NULL_HANDLE;
    bool wasBack = false;
    double lastBackTime = 0;
    bool wasA = false;
    bool grabbing = false;
    XrVector3f grabPrev{};
    XrSpace aimSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    XrPath handPath[2] = {XR_NULL_PATH, XR_NULL_PATH};
    bool wasDown = false;
    bool playing = false;
    bool lastPlaying = false;
    uint64_t inputTicks = 0;
    bool rayValid[2] = {false, false};
    XrPosef rayPose[2]{};
    bool cursorOn = false;
    float cursorX = 0, cursorY = 0;
    XrPosef headPose{};
    bool headValid = false;
    bool gazeMode = false;
    XrTime lastTime = 0;
    float dwellMs = 0;
    bool dwellFired = false;
    float dwellX = 0, dwellY = 0;
    float downX = 0, downY = 0;
    bool dragging = false;
    float smoothX = 0, smoothY = 0;
    bool smoothInit = false;
    GLuint anaProg = 0, anaFbo = 0, anaTex = 0, anaVbo = 0;
    int anaW = 160, anaH = 112;
    float mediaPosMs = 0;         // pushed from the player, so seeks count
    float nextSampleAt = 0;
    int schedIdx = 0;
    bool settled = false;
    bool hasPrior = false;        // a remembered verdict for this folder
    bool loggedTexM = false;
    bool dumpedSample = false;
    int appliedMode = -2;
    float appliedTol = -1, appliedFea = -1, appliedKey[3] = {-1, -1, -1};
    bool autoKey = true;
    bool detected = false;
    std::vector<Detection> dets;
    float dwellProgress = 0;
};

// set by the UI thread, consumed by the render thread (it owns the GL context)
static std::map<std::string, float> g_pending;
static bool g_cfgDirty = false;

static std::string cfgs(App *a, const char *k, const char *dflt) {
    auto it = a->cfg.find(k);
    return it == a->cfg.end() || it->second.empty() ? std::string(dflt) : it->second;
}
static float cfgf(App *a, const char *k, float dflt) {
    auto it = a->cfg.find(k);
    if (it == a->cfg.end() || it->second.empty()) return dflt;
    return std::strtof(it->second.c_str(), nullptr);
}

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, nullptr, log); LOGE("shader: %s", log); }
    return s;
}

static bool initGl(App *a) {
    a->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (a->dpy == EGL_NO_DISPLAY || !eglInitialize(a->dpy, nullptr, nullptr)) { LOGE("eglInitialize"); return false; }
    const EGLint attrs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 0, EGL_NONE };
    EGLint n = 0;
    if (!eglChooseConfig(a->dpy, attrs, &a->eglCfg, 1, &n) || n < 1) { LOGE("eglChooseConfig"); return false; }
    const EGLint ctxAttrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    a->ctx = eglCreateContext(a->dpy, a->eglCfg, EGL_NO_CONTEXT, ctxAttrs);
    if (a->ctx == EGL_NO_CONTEXT) { LOGE("eglCreateContext"); return false; }
    const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    a->surf = eglCreatePbufferSurface(a->dpy, a->eglCfg, pb);
    if (!eglMakeCurrent(a->dpy, a->surf, a->surf, a->ctx)) { LOGE("eglMakeCurrent"); return false; }
    LOGI("GL %s | %s", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    a->prog = glCreateProgram();
    glAttachShader(a->prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(a->prog, compile(GL_FRAGMENT_SHADER, FS));
    glBindAttribLocation(a->prog, 0, "p");
    glLinkProgram(a->prog);
    GLint ok = 0; glGetProgramiv(a->prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(a->prog, sizeof log, nullptr, log); LOGE("link: %s", log); return false; }
    for (const char *name : {"uTex","uInvVP","uTexM","uZoom","uKey","uTol","uFea","uEro","uDes","uAA",
                             "uFill","uTexel","uProj","uStereo","uEye","uOut","uKeyChan","uKeyOn","uMode","uTest",
                             "uVideoOn","uDim","uFlipV"})
        a->u[name] = glGetUniformLocation(a->prog, name);

    const float quad[] = { -1,-1,  1,-1, -1,1,  1,1 };
    glGenBuffers(1, &a->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, a->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glGenFramebuffers(1, &a->fbo);

    a->laserProg = glCreateProgram();
    glAttachShader(a->laserProg, compile(GL_VERTEX_SHADER, LASER_VS));
    glAttachShader(a->laserProg, compile(GL_FRAGMENT_SHADER, LASER_FS));
    glBindAttribLocation(a->laserProg, 0, "p");
    glLinkProgram(a->laserProg);
    a->laserMVP = glGetUniformLocation(a->laserProg, "uMVP");
    a->laserCol = glGetUniformLocation(a->laserProg, "uCol");
    glGenBuffers(1, &a->laserVbo);

    glGenTextures(1, &a->tex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, a->tex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return true;
}

static bool initXrSession(App *a) {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReq = nullptr;
    XRC(xrGetInstanceProcAddr(a->instance, "xrGetOpenGLESGraphicsRequirementsKHR",
                              (PFN_xrVoidFunction *)&getReq), "get graphics req fn");
    XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XRC(getReq(a->instance, a->system, &req), "xrGetOpenGLESGraphicsRequirements");

    XrGraphicsBindingOpenGLESAndroidKHR bind{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    bind.display = a->dpy; bind.config = a->eglCfg; bind.context = a->ctx;

    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &bind; sci.systemId = a->system;
    XRC(xrCreateSession(a->instance, &sci, &a->session), "xrCreateSession");

    XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1;
    XRC(xrCreateReferenceSpace(a->session, &rsci, &a->space), "xrCreateReferenceSpace");

    uint32_t n = 0;
    XRC(xrEnumerateViewConfigurationViews(a->instance, a->system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr), "count views");
    a->viewCfgs.assign(n, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    XRC(xrEnumerateViewConfigurationViews(a->instance, a->system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, a->viewCfgs.data()), "views");

    uint32_t fn = 0;
    xrEnumerateSwapchainFormats(a->session, 0, &fn, nullptr);
    std::vector<int64_t> formats(fn);
    if (fn) xrEnumerateSwapchainFormats(a->session, fn, &fn, formats.data());
    int64_t want = 0;
    for (int64_t f : formats) if (f == GL_RGBA8) { want = f; break; }
    if (!want) for (int64_t f : formats) if (f == GL_SRGB8_ALPHA8) { want = f; break; }
    if (!want && fn) want = formats[0];
    LOGI("swapchain format 0x%llx of %u offered", (unsigned long long)want, fn);

    for (uint32_t i = 0; i < n; i++) {
        Swap s;
        s.w = a->viewCfgs[i].recommendedImageRectWidth;
        s.h = a->viewCfgs[i].recommendedImageRectHeight;
        XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        ci.format = want; ci.sampleCount = 1;
        ci.width = s.w; ci.height = s.h;
        ci.faceCount = 1; ci.arraySize = 1; ci.mipCount = 1;
        XRC(xrCreateSwapchain(a->session, &ci, &s.handle), "xrCreateSwapchain");
        uint32_t in = 0;
        xrEnumerateSwapchainImages(s.handle, 0, &in, nullptr);
        s.images.assign(in, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        xrEnumerateSwapchainImages(s.handle, in, &in,
                                   (XrSwapchainImageBaseHeader *)s.images.data());
        LOGI("view %u swapchain %ux%u, %u images", i, s.w, s.h, in);
        a->swaps.push_back(std::move(s));
    }

    uint32_t bn = 0;
    xrEnumerateEnvironmentBlendModes(a->instance, a->system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &bn, nullptr);
    std::vector<XrEnvironmentBlendMode> modes(bn);
    if (bn) xrEnumerateEnvironmentBlendModes(a->instance, a->system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, bn, &bn, modes.data());
    a->blend = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    const bool wantAlpha = cfgs(a, "out", "alpha") == "alpha";
    for (auto m : modes)
        if (wantAlpha && m == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) a->blend = m;
    LOGI("environment blend mode %d", (int)a->blend);
    return true;
}


// ---------------------------------------------------------- UI panel

// XR_KHR_android_surface_swapchain hands back an Android Surface that the
// compositor samples directly: the menu is drawn by ordinary Android views on
// the UI thread, with no GL path of our own and no text rendering to write.
static bool initPanel(App *a, JNIEnv *env) {
    PFN_xrCreateSwapchainAndroidSurfaceKHR create = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(a->instance, "xrCreateSwapchainAndroidSurfaceKHR",
                                        (PFN_xrVoidFunction *)&create)) || !create) {
        LOGE("xrCreateSwapchainAndroidSurfaceKHR unavailable");
        return false;
    }
    // XR_KHR_android_surface_swapchain requires format, sampleCount, faceCount,
    // arraySize and mipCount to be ZERO - the Surface's producer decides them.
    // Passing the usual 1s returns XR_ERROR_VALIDATION_FAILURE (-1).
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.width = (uint32_t)a->panelW;
    ci.height = (uint32_t)a->panelH;
    ci.format = 0; ci.sampleCount = 0; ci.faceCount = 0; ci.arraySize = 0; ci.mipCount = 0;
    ci.usageFlags = 0;
    jobject surface = nullptr;
    XrResult r = create(a->session, &ci, &a->panelSwap, &surface);
    if (XR_FAILED(r) || !surface) { LOGE("panel swapchain -> %d", (int)r); return false; }
    LOGI("panel swapchain %dx%d ok", a->panelW, a->panelH);
    env->CallVoidMethod(a->activity, a->midPanelSurface, surface);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    return true;
}

static bool initInput(App *a) {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "ui");
    std::strcpy(asci.localizedActionSetName, "UI");
    asci.priority = 0;
    XRC(xrCreateActionSet(a->instance, &asci, &a->actionSet), "xrCreateActionSet");

    xrStringToPath(a->instance, "/user/hand/left",  &a->handPath[0]);
    xrStringToPath(a->instance, "/user/hand/right", &a->handPath[1]);

    XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(aci.actionName, "aim");
    std::strcpy(aci.localizedActionName, "Aim");
    aci.actionType = XR_ACTION_TYPE_POSE_INPUT;
    aci.countSubactionPaths = 2; aci.subactionPaths = a->handPath;
    XRC(xrCreateAction(a->actionSet, &aci, &a->aimAction), "create aim action");

    XrActionCreateInfo sci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(sci.actionName, "select");
    std::strcpy(sci.localizedActionName, "Select");
    sci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    sci.countSubactionPaths = 2; sci.subactionPaths = a->handPath;
    XRC(xrCreateAction(a->actionSet, &sci, &a->selectAction), "create select action");

    XrActionCreateInfo tci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(tci.actionName, "scroll");
    std::strcpy(tci.localizedActionName, "Scroll");
    tci.actionType = XR_ACTION_TYPE_VECTOR2F_INPUT;
    tci.countSubactionPaths = 2; tci.subactionPaths = a->handPath;
    XRC(xrCreateAction(a->actionSet, &tci, &a->stickAction), "create scroll action");

    XrActionCreateInfo bci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(bci.actionName, "back");
    std::strcpy(bci.localizedActionName, "Back");
    bci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    bci.countSubactionPaths = 2; bci.subactionPaths = a->handPath;
    XRC(xrCreateAction(a->actionSet, &bci, &a->backAction), "create back action");

    XrActionCreateInfo gci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(gci.actionName, "grab");
    std::strcpy(gci.localizedActionName, "Grab panel");
    gci.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
    gci.countSubactionPaths = 2; gci.subactionPaths = a->handPath;
    XRC(xrCreateAction(a->actionSet, &gci, &a->gripAction), "create grab action");

    XrActionCreateInfo aaci{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(aaci.actionName, "aplay");
    std::strcpy(aaci.localizedActionName, "A play/pause");
    aaci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    aaci.countSubactionPaths = 1; aaci.subactionPaths = &a->handPath[0];
    XRC(xrCreateAction(a->actionSet, &aaci, &a->aButtonAction), "create A button action");

    // Suggest bindings for the PICO profile and the universal one. A boolean
    // action bound to a float input is legal: the runtime thresholds it.
    struct { const char *profile, *aim, *click, *stick, *backL, *backR, *grip, *aBtn; } profiles[] = {
        {"/interaction_profiles/bytedance/pico4_controller",
         "/input/aim/pose", "/input/trigger/value", "/input/thumbstick",
         "/user/hand/left/input/y/click", "/user/hand/right/input/b/click",
         "/input/squeeze/value",
         "/user/hand/left/input/x/click"},
        {"/interaction_profiles/khr/simple_controller",
         "/input/aim/pose", "/input/select/click", nullptr,    // has no stick
         "/user/hand/left/input/menu/click", "/user/hand/right/input/menu/click",
         nullptr,
         "/input/a/click"},
    };
    for (auto &p : profiles) {
        XrPath profile;
        if (XR_FAILED(xrStringToPath(a->instance, p.profile, &profile))) continue;
        std::vector<XrActionSuggestedBinding> binds;
        for (int h = 0; h < 2; h++) {
            const std::string hand = h == 0 ? "/user/hand/left" : "/user/hand/right";
            XrPath path;
            if (XR_SUCCEEDED(xrStringToPath(a->instance, (hand + p.aim).c_str(), &path)))
                binds.push_back({a->aimAction, path});
            if (XR_SUCCEEDED(xrStringToPath(a->instance, (hand + p.click).c_str(), &path)))
                binds.push_back({a->selectAction, path});
            if (p.stick && XR_SUCCEEDED(xrStringToPath(a->instance, (hand + p.stick).c_str(), &path)))
                binds.push_back({a->stickAction, path});
            const char *back = (h == 0) ? p.backL : p.backR;
            if (back && XR_SUCCEEDED(xrStringToPath(a->instance, back, &path)))
                binds.push_back({a->backAction, path});
            if (p.grip && XR_SUCCEEDED(xrStringToPath(a->instance, (hand + p.grip).c_str(), &path)))
                binds.push_back({a->gripAction, path});
            if (h == 0 && p.aBtn && XR_SUCCEEDED(xrStringToPath(a->instance, p.aBtn, &path)))
                binds.push_back({a->aButtonAction, path});
        }
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = profile;
        sb.countSuggestedBindings = (uint32_t)binds.size();
        sb.suggestedBindings = binds.data();
        XrResult r = xrSuggestInteractionProfileBindings(a->instance, &sb);
        LOGI("bindings for %s -> %d", p.profile, (int)r);
    }

    for (int h = 0; h < 2; h++) {
        XrActionSpaceCreateInfo asp{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asp.action = a->aimAction;
        asp.subactionPath = a->handPath[h];
        asp.poseInActionSpace.orientation.w = 1;
        if (XR_FAILED(xrCreateActionSpace(a->session, &asp, &a->aimSpace[h])))
            LOGW("no aim space for hand %d", h);
    }

    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1; at.actionSets = &a->actionSet;
    XRC(xrAttachSessionActionSets(a->session, &at), "xrAttachSessionActionSets");
    LOGI("input ready");
    return true;
}

/* The panel is anchored where the user is looking the first time the session
   renders, not at LOCAL's origin: LOCAL is fixed at whatever direction the
   headset faced when the session started, which can leave the menu behind the
   user with no way to find it. Yaw only, so the panel stays upright. */
static void anchorPanel(App *a, const XrPosef &head) {
    const float x = head.orientation.x, y = head.orientation.y;
    const float z = head.orientation.z, w = head.orientation.w;
    const float yaw = std::atan2(2.0f * (w * y + x * z), 1.0f - 2.0f * (y * y + x * x));
    const float s2 = std::sin(yaw * 0.5f), c2 = std::cos(yaw * 0.5f);

    XrPosef p{};
    p.orientation = {0.0f, s2, 0.0f, c2};
    p.position = { head.position.x - std::sin(yaw) * a->panelDist,
                   head.position.y,
                   head.position.z - std::cos(yaw) * a->panelDist };
    a->panelAnchor = p;
    a->anchored = true;
    LOGI("panel anchored at (%.2f %.2f %.2f) yaw %.0f deg",
         p.position.x, p.position.y, p.position.z, yaw * 57.2958f);
}

static XrPosef panelPose(App *a) {
    if (a->anchored) return a->panelAnchor;
    XrPosef p{};
    p.orientation.w = 1;
    p.position = {0.0f, 0.0f, -a->panelDist};
    return p;
}

/* Controller ray against the panel plane, in panel pixels. The panel is the
   z = -panelDist plane in LOCAL space, so the intersection is a plain ratio -
   no general plane maths needed, which keeps this auditable. */
static bool rayToPanel(App *a, const XrPosef &pose, float *px, float *py) {
    const M4 m = poseToWorld(pose);
    // into the panel's frame, where the panel is simply the z = 0 plane
    const M4 inv = inverse(poseToWorld(panelPose(a)));
    const float wx = m.m[12], wy = m.m[13], wz = m.m[14];
    const float fx = -m.m[8], fy = -m.m[9], fz = -m.m[10];    // -Z is forward
    const float ox = inv.m[0]*wx + inv.m[4]*wy + inv.m[8]*wz + inv.m[12];
    const float oy = inv.m[1]*wx + inv.m[5]*wy + inv.m[9]*wz + inv.m[13];
    const float oz = inv.m[2]*wx + inv.m[6]*wy + inv.m[10]*wz + inv.m[14];
    const float dx = inv.m[0]*fx + inv.m[4]*fy + inv.m[8]*fz;
    const float dy = inv.m[1]*fx + inv.m[5]*fy + inv.m[9]*fz;
    const float dz = inv.m[2]*fx + inv.m[6]*fy + inv.m[10]*fz;
    if (dz >= -1e-4f) return false;                           // pointing away
    const float t = -oz / dz;
    if (t <= 0) return false;
    const float hx = ox + dx * t, hy = oy + dy * t;
    const float halfW = a->panelMetres * 0.5f;
    const float halfH = halfW * (float)a->panelH / (float)a->panelW;
    const float u = (hx + halfW) / (2 * halfW);
    const float v = 1.0f - (hy + halfH) / (2 * halfH);
    if (u < 0 || u > 1 || v < 0 || v > 1) return false;
    *px = u * (float)a->panelW;
    *py = v * (float)a->panelH;
    return true;
}

static void pumpInput(App *a, JNIEnv *env, XrTime t, XrTime fsPredicted) {
    XrActiveActionSet active{a->actionSet, XR_NULL_PATH};
    XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1; si.activeActionSets = &active;
    XrResult sync = xrSyncActions(a->session, &si);

    // one diagnostic line a second: enough to see why input is or is not live,
    // without drowning logcat at 72 Hz
    const bool chatty = (++a->inputTicks % 72) == 0;
    if (chatty && sync != XR_SUCCESS) LOGW("xrSyncActions -> %d", (int)sync);

    bool down = false;
    for (int h = 0; h < 2; h++) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->selectAction; gi.subactionPath = a->handPath[h];
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        XrResult r = xrGetActionStateBoolean(a->session, &gi, &st);
        if (XR_SUCCEEDED(r) && st.isActive && st.currentState) down = true;
        if (chatty) {
            XrInteractionProfileState ip{XR_TYPE_INTERACTION_PROFILE_STATE};
            char name[XR_MAX_PATH_LENGTH] = "none";
            if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(a->session, a->handPath[h], &ip)) &&
                ip.interactionProfile != XR_NULL_PATH) {
                uint32_t len = 0;
                xrPathToString(a->instance, ip.interactionProfile, sizeof name, &len, name);
            }
            LOGI("hand %d: profile=%s select(r=%d active=%d state=%d)",
                 h, name, (int)r, (int)st.isActive, (int)st.currentState);
        }
    }

    float px = 0, py = 0;
    bool hit = false;
    for (int h = 0; h < 2 && !hit; h++) {
        if (!a->aimSpace[h]) continue;
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        XrResult r = xrLocateSpace(a->aimSpace[h], a->space, t, &loc);
        const bool ok = XR_SUCCEEDED(r) &&
                        (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
        if (ok) {
            hit = rayToPanel(a, loc.pose, &px, &py);
            a->rayValid[h] = true;
            a->rayPose[h] = loc.pose;
        } else {
            a->rayValid[h] = false;
        }
        if (chatty) {
            const M4 m = poseToWorld(loc.pose);
            LOGI("hand %d: locate r=%d flags=0x%x pos=(%.2f %.2f %.2f) fwd=(%.2f %.2f %.2f) hit=%d (%.0f,%.0f)",
                 h, (int)r, (unsigned)loc.locationFlags,
                 loc.pose.position.x, loc.pose.position.y, loc.pose.position.z,
                 -m.m[8], -m.m[9], -m.m[10], (int)hit, px, py);
        }
    }
    /* If no controller pose is tracked, point with the head instead. A menu
       that cannot be reached is worse than an imprecise one, and this also
       keeps the app usable while the controller binding question is open. */
    a->gazeMode = false;
    if (!hit && !a->rayValid[0] && !a->rayValid[1] && a->headValid) {
        hit = rayToPanel(a, a->headPose, &px, &py);
        a->gazeMode = hit;
        if (chatty) LOGI("gaze fallback: hit=%d (%.0f,%.0f)", (int)hit, px, py);
    }

    if (hit) {
        if (!a->smoothInit) { a->smoothX = px; a->smoothY = py; a->smoothInit = true; }
        a->smoothX += (px - a->smoothX) * 0.45f;      // enough to calm tremor,
        a->smoothY += (py - a->smoothY) * 0.45f;      // not enough to feel laggy
        px = a->smoothX; py = a->smoothY;
    } else {
        a->smoothInit = false;
    }

    a->cursorOn = hit;
    a->cursorX = px; a->cursorY = py;

    const float dt = a->lastTime ? (float)((t - a->lastTime) / 1000000) : 0.0f;
    a->lastTime = t;

    /* Dwell click, used only when no controller select is reporting. Holding
       the cursor still on a control for 1.5 s counts as a tap, so the menu
       works with no working button at all. */
    bool selectLive = false;
    for (int h = 0; h < 2; h++) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->selectAction; gi.subactionPath = a->handPath[h];
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_SUCCEEDED(xrGetActionStateBoolean(a->session, &gi, &st)) && st.isActive)
            selectLive = true;
    }
    if (!selectLive && hit && a->panelVisible) {
        if (std::fabs(px - a->dwellX) < 26 && std::fabs(py - a->dwellY) < 26) {
            a->dwellMs += dt;
            if (a->dwellMs > 1500 && !a->dwellFired) {
                a->dwellFired = true;
                env->CallVoidMethod(a->activity, a->midPanelTouch, px, py, (jint)0);
                env->CallVoidMethod(a->activity, a->midPanelTouch, px, py, (jint)1);
                LOGI("dwell click at %.0f,%.0f", px, py);
            }
        } else {
            a->dwellX = px; a->dwellY = py; a->dwellMs = 0; a->dwellFired = false;
        }
    } else {
        a->dwellMs = 0; a->dwellFired = false;
    }
    a->dwellProgress = (!selectLive && hit && !a->dwellFired)
                       ? std::fmin(a->dwellMs / 1500.0f, 1.0f) : 0.0f;

    /* Back, the stick and grabbing all have to work with the menu hidden -
       scrubbing a film you are actually watching is the main case, and the
       old code returned before any of them because the panel was not up. */
    bool backDown = false;
    for (int h = 0; h < 2; h++) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->backAction; gi.subactionPath = a->handPath[h];
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_SUCCEEDED(xrGetActionStateBoolean(a->session, &gi, &st)) &&
            st.isActive && st.currentState) backDown = true;
    }
    if (backDown && !a->wasBack && a->midBack) {
        if (a->panelVisible) {
            // Single B: close panel, don't consume further
            a->panelVisible = false;
            LOGI("back single-press: closing panel");
            a->wasBack = true;
            a->lastBackTime = fsPredicted / 1000000.0f;
            return;
        }
        float now = fsPredicted / 1000000.0f;
        if (a->lastBackTime < 0 || now - a->lastBackTime < 0.5) {
            // Double-press: open mid-bar
            LOGI("back double-press: opening mid-bar");
            env->CallVoidMethod(a->activity, a->midBack);
            a->panelVisible = true;
            a->lastBackTime = -1000.0;
            a->wasBack = true;
        } else {
            a->lastBackTime = now;
            LOGI("back first press: showing mid-bar, double-press again to open panel");
            env->CallVoidMethod(a->activity, a->midBack);
            a->wasBack = true;
        }
    }

    float stickX = 0, stickY = 0;
    int stickActive = 0;
    for (int h = 0; h < 2; h++) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->stickAction; gi.subactionPath = a->handPath[h];
        XrActionStateVector2f st{XR_TYPE_ACTION_STATE_VECTOR2F};
        if (XR_SUCCEEDED(xrGetActionStateVector2f(a->session, &gi, &st)) && st.isActive) {
            stickActive |= (1 << h);
            if (std::fabs(st.currentState.y) > std::fabs(stickY)) stickY = st.currentState.y;
            if (std::fabs(st.currentState.x) > std::fabs(stickX)) stickX = st.currentState.x;
        }
    }


    // A button: pause/play during playback
    bool aDown = false;
    {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->aButtonAction; gi.subactionPath = a->handPath[0];
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_SUCCEEDED(xrGetActionStateBoolean(a->session, &gi, &st)) &&
            st.isActive && st.currentState) aDown = true;
    }
    if (aDown && !a->wasA && a->midAButton && a->playing) {
        LOGI("A button: pause/play toggle");
        env->CallVoidMethod(a->activity, a->midAButton);
    }
    a->wasA = aDown;

    // grab the panel with the grip and carry it where you want it
    int grabHand = -1;
    for (int h = 0; h < 2; h++) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a->gripAction; gi.subactionPath = a->handPath[h];
        XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
        if (XR_SUCCEEDED(xrGetActionStateFloat(a->session, &gi, &st)) &&
                st.isActive && st.currentState > 0.6f && a->rayValid[h]) { grabHand = h; break; }
    }
    if (grabHand >= 0 && a->anchored) {
        const XrVector3f cp = a->rayPose[grabHand].position;
        if (!a->grabbing) { a->grabbing = true; a->grabPrev = cp; a->panelVisible = true;
                            LOGI("panel grabbed by hand %d", grabHand); }
        a->panelAnchor.position.x += cp.x - a->grabPrev.x;
        a->panelAnchor.position.y += cp.y - a->grabPrev.y;
        a->panelAnchor.position.z += cp.z - a->grabPrev.z;
        a->grabPrev = cp;
        // stick pushes it away and pulls it back while held
        if (std::fabs(stickY) > 0.15f && a->headValid) {
            const M4 hm = poseToWorld(a->headPose);
            const float k = stickY * 0.03f;
            a->panelAnchor.position.x += -hm.m[8] * k;
            a->panelAnchor.position.y += -hm.m[9] * k;
            a->panelAnchor.position.z += -hm.m[10] * k;
        }
        // Single click: exit video if already playing and panel hidden
        if (a->playing && !a->panelVisible) {
            if (down && !a->wasDown && a->midStopVideo) {
                LOGI("Single click: exit video");
                env->CallVoidMethod(a->activity, a->midStopVideo);
                a->wasDown = true;
                return;
            }
        }
    } else if (a->grabbing) {
        a->grabbing = false;
        LOGI("panel released at (%.2f %.2f %.2f)", a->panelAnchor.position.x,
             a->panelAnchor.position.y, a->panelAnchor.position.z);
    }

    if (chatty)
        LOGI("stick active=0x%x x=%.2f y=%.2f grab=%d", stickActive, stickX, stickY,
             (int)a->grabbing);

    if (!a->grabbing && a->midScroll &&
        (std::fabs(stickX) > 0.15f || std::fabs(stickY) > 0.15f)) {
        const float dtS = 0.014f;
        // Check if trigger is held for zoom/rotate vs scroll
        float trigR = 0;
        for (int h = 0; h < 2; h++) {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.action = a->triggerAction; gi.subactionPath = a->handPath[h];
            XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
            if (XR_SUCCEEDED(xrGetActionStateFloat(a->session, &gi, &st)) && st.isActive)
                trigR = std::max(trigR, st.currentState);
        }
        if (trigR > 0.2f) {
            // trigger + stick = zoom/rotate (like web player)
            a->config.zoom += stickY * -0.02f;
            a->config.zoom = std::max(-0.8f, std::min(2.0f, a->config.zoom));
            a->config.rotation += stickX * -2.0f;
            while (a->config.rotation > 180.0) a->config.rotation -= 360.0;
            while (a->config.rotation < -180.0) a->config.rotation += 360.0;
            a->scrubbing = true;
        } else {
            // stick alone = scroll/scrub
            env->CallVoidMethod(a->activity, a->midScroll, (jfloat)stickX,
                                (jfloat)stickY, (jfloat)dtS);
        }
    }

    if (!a->panelVisible) {
        if (down && !a->wasDown) { a->panelVisible = true; LOGI("panel back"); }
        a->wasDown = down;
        return;
    }

    /* 0 = DOWN, 1 = UP, 2 = MOVE.
       A laser at arm's length jitters by several panel pixels, and Android
       treats any movement past its touch slop as a scroll: the ScrollView then
       claims the gesture and the button under the cursor receives a cancel
       instead of a click, which is exactly "I can only scroll, never click".
       So MOVE is withheld until the pointer has travelled far enough to be a
       deliberate drag, and a release that never crossed that line is delivered
       at the press point - a clean tap no parent can steal. */
    const float DRAG_SLOP = 34.0f;
    if (hit) {
        if (down && !a->wasDown) {
            a->downX = px; a->downY = py; a->dragging = false;
            env->CallVoidMethod(a->activity, a->midPanelTouch, px, py, (jint)0);
        } else if (down && a->wasDown) {
            if (!a->dragging) {
                const float dx2 = px - a->downX, dy2 = py - a->downY;
                if (std::sqrt(dx2 * dx2 + dy2 * dy2) > DRAG_SLOP) a->dragging = true;
            }
            if (a->dragging)
                env->CallVoidMethod(a->activity, a->midPanelTouch, px, py, (jint)2);
        } else if (!down && a->wasDown) {
            const float ux = a->dragging ? px : a->downX;
            const float uy = a->dragging ? py : a->downY;
            env->CallVoidMethod(a->activity, a->midPanelTouch, ux, uy, (jint)1);
            a->dragging = false;
        }
    } else if (a->wasDown && !down) {
        env->CallVoidMethod(a->activity, a->midPanelTouch, a->downX, a->downY, (jint)1);
        a->dragging = false;
    }
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    a->wasDown = down;
}

static void drawEye(App *a, int eye, const XrView &view, const float *texM) {
    Swap &s = a->swaps[eye];
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(xrAcquireSwapchainImage(s.handle, &ai, &idx))) return;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    if (XR_FAILED(xrWaitSwapchainImage(s.handle, &wi))) return;

    glBindFramebuffer(GL_FRAMEBUFFER, a->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           s.images[idx].image, 0);
    glViewport(0, 0, (GLsizei)s.w, (GLsizei)s.h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    const M4 proj = projectionFromFov(view.fov, 0.05f, 100.0f);
    const M4 world = poseToWorld(view.pose);
    const M4 invVP = mul(world, inverse(proj));

    glUseProgram(a->prog);
    glUniformMatrix4fv(a->u["uInvVP"], 1, GL_FALSE, invVP.m);
    glUniformMatrix4fv(a->u["uTexM"], 1, GL_FALSE, texM);
    glUniform1i(a->u["uEye"], eye);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, a->tex);
    glUniform1i(a->u["uTex"], 0);

    glBindBuffer(GL_ARRAY_BUFFER, a->vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // laser: one line per tracked controller, out to the panel or 3 m
    const M4 viewM = inverse(world);
    const M4 mvp = mul(proj, viewM);
    glUseProgram(a->laserProg);
    glUniformMatrix4fv(a->laserMVP, 1, GL_FALSE, mvp.m);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glLineWidth(6.0f);
    for (int h = 0; h < 3; h++) {
        const bool gaze = (h == 2);
        if (gaze ? !a->gazeMode : !a->rayValid[h]) continue;
        const M4 cm = poseToWorld(gaze ? a->headPose : a->rayPose[h]);
        const float ox = cm.m[12], oy = cm.m[13], oz = cm.m[14];
        const float dx = -cm.m[8], dy = -cm.m[9], dz = -cm.m[10];
        float len = 3.0f;
        {
            const M4 inv = inverse(poseToWorld(panelPose(a)));
            const float lz = inv.m[2]*ox + inv.m[6]*oy + inv.m[10]*oz + inv.m[14];
            const float ldz = inv.m[2]*dx + inv.m[6]*dy + inv.m[10]*dz;
            if (ldz < -1e-4f) {
                const float t = -lz / ldz;
                if (t > 0 && t < len) len = t;
            }
        }
        const float verts[6] = { ox, oy, oz, ox + dx * len, oy + dy * len, oz + dz * len };
        glBindBuffer(GL_ARRAY_BUFFER, a->laserVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
        // gaze ray is dimmer, so it reads as a fallback rather than a controller
        if (gaze) glUniform4f(a->laserCol, 0.55f, 0.75f, 0.95f, 0.35f);
        else      glUniform4f(a->laserCol, 0.30f, 0.66f, 1.0f, 0.85f);
        glDrawArrays(GL_LINES, 0, 2);
    }
    glDisable(GL_BLEND);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(s.handle, &ri);
}


// ---------------------------------------------------------------- detect

struct Detection {
    bool valid = false, retry = false;
    int mode = -1;                 // -1 none, 0 dist, 1 blue, 2 green, 3 black
    float key[3] = {0, 0, 0};
    float tol = 40, fea = 20, fill = 0;
    float blackFrac = 0, blueFrac = 0, greenFrac = 0, domShare = 0, spread = 0;
    float pos = 0;                // media position this reading came from
};

/* Where to sample, in media position. Scenes very often open on a logo or a
   lead-in shot with a different backdrop entirely, so the first seconds are
   the worst possible place to decide the key for a whole film. The 1 s
   reading exists only so something is keyed immediately; everything from 20 s
   on is what actually gets trusted, and sampling continues through the film
   so a mid-way change of set is picked up too. */
static float sampleMark(int i) {
    /* Measured on this library: SwallowBay's frame at 2 s is 52% black - not
       black enough to look like a fade, dark enough to be classified as
       already-composited - and reads correctly as a blue screen from 10 s on.
       vr-pornnow measures its green as (17,137,0) at 10 s but (17,217,0) from
       30 s. So nothing before 10 s is worth sampling, and nothing before 20 s
       is worth trusting on its own. */
    static const float marks[] = {10000, 25000, 50000, 90000, 150000};
    const int n = (int)(sizeof(marks) / sizeof(marks[0]));
    if (i < n) return marks[i];
    return marks[n - 1] + 120000.f * (i - n + 1);
}

static void initAnalysis(App *a) {
    if (a->anaProg) return;
    {
        const std::string ster = cfgs(a, "stereo", "lr");
        float sw = cfgf(a, "tw", 8192), sh = cfgf(a, "th", 4096);
        if (ster == "lr") sw *= 0.5f; else if (ster == "tb") sh *= 0.5f;
        if (sw > 0) a->anaH = std::min(256, std::max(8, (int)std::lround(160.0 * sh / sw)));
        LOGI("analysis sample %dx%d", a->anaW, a->anaH);
    }
    a->anaProg = glCreateProgram();
    glAttachShader(a->anaProg, compile(GL_VERTEX_SHADER, ANA_VS));
    glAttachShader(a->anaProg, compile(GL_FRAGMENT_SHADER, ANA_FS));
    glLinkProgram(a->anaProg);

    const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenBuffers(1, &a->anaVbo);
    glBindBuffer(GL_ARRAY_BUFFER, a->anaVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

    glGenTextures(1, &a->anaTex);
    glBindTexture(GL_TEXTURE_2D, a->anaTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, a->anaW, a->anaH, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenFramebuffers(1, &a->anaFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, a->anaFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           a->anaTex, 0);
    const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) LOGE("analysis fbo incomplete 0x%x", st);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* Port of the web player's detector, which is the behaviour being matched:
   a mostly-black frame is already composited, a backdrop that leads strongly
   in one channel across a wide brightness range needs a difference key, and a
   single tight colour cluster takes a distance key. */
static Detection analyse(const std::vector<uint8_t> &px, int w, int h) {
    Detection d;
    const int n = w * h;
    if (n <= 0) return d;
    d.valid = true;

    int black = 0, blue = 0, green = 0;
    float bDarkL = 1e9f, bBrightL = -1;
    int bDark[3] = {0, 0, 0}, bBright[3] = {0, 0, 0};
    static std::vector<int> hist;
    hist.assign(32768, 0);

    for (int i = 0; i < n; i++) {
        const int r = px[i * 4], g = px[i * 4 + 1], b = px[i * 4 + 2];
        const int mx = std::max(r, std::max(g, b));
        if (mx < 34) black++;
        const int bd = b - std::max(r, g);
        const int gd = g - std::max(r, b);
        if (bd > 18) {
            blue++;
            const float l = (float)(r + g + b);
            if (l < bDarkL)   { bDarkL = l;   bDark[0] = r;   bDark[1] = g;   bDark[2] = b; }
            if (l > bBrightL) { bBrightL = l; bBright[0] = r; bBright[1] = g; bBright[2] = b; }
        }
        if (gd > 18) green++;
        hist[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)]++;
    }

    int domQ = 0, domN = 0;
    for (int q = 0; q < 32768; q++) if (hist[q] > domN) { domN = hist[q]; domQ = q; }

    double sr = 0, sg = 0, sb = 0; int sn = 0;
    for (int i = 0; i < n; i++) {
        const int r = px[i * 4], g = px[i * 4 + 1], b = px[i * 4 + 2];
        if ((((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) == domQ) {
            sr += r; sg += g; sb += b; sn++;
        }
    }
    const float dom[3] = { sn ? (float)(sr / sn) : 0.f,
                           sn ? (float)(sg / sn) : 0.f,
                           sn ? (float)(sb / sn) : 0.f };

    d.domShare  = (float)domN / n;
    d.blackFrac = (float)black / n;
    d.blueFrac  = (float)blue / n;
    d.greenFrac = (float)green / n;
    d.spread = (bBrightL >= 0) ? std::sqrt(
        std::pow((float)(bBright[0] - bDark[0]), 2.f) +
        std::pow((float)(bBright[1] - bDark[1]), 2.f) +
        std::pow((float)(bBright[2] - bDark[2]), 2.f)) : 0.f;

    // an opening title card or a fade is black everywhere; real pre-keyed
    // footage still has a lit subject in the middle of the frame
    if (d.blackFrac > 0.95f) { d.retry = true; return d; }

    if (d.blackFrac >= 0.12f && std::max(dom[0], std::max(dom[1], dom[2])) < 40.f) {
        d.mode = 3;                                   // black / pre-keyed
    } else if (d.blueFrac >= 0.15f || d.greenFrac >= 0.15f) {
        const bool isBlue = d.blueFrac >= d.greenFrac;
        d.mode = (d.domShare >= 0.30f && d.spread < 90.f) ? 0 : (isBlue ? 1 : 2);
    } else if (d.domShare >= 0.22f) {
        d.mode = 0;
    } else {
        d.mode = -1;                                  // ordinary VR, no key
        return d;
    }

    if (d.mode == 0) {
        d.key[0] = dom[0]; d.key[1] = dom[1]; d.key[2] = dom[2];
        /* Tolerance from the valley in the distance histogram. A percentile
           is wrong here: when the backdrop is most of the frame the 90th
           percentile lands inside the subject. The background is a sharp
           spike at distance ~0, so walk out from the peak until density
           collapses, then add a margin for noise and 4:2:0 chroma. */
        int bins[76] = {0};
        for (int i = 0; i < n; i++) {
            const float dr = px[i * 4]     - dom[0];
            const float dg = px[i * 4 + 1] - dom[1];
            const float db = px[i * 4 + 2] - dom[2];
            const float e = std::sqrt(dr * dr + dg * dg + db * db);
            if (e < 150.f) bins[(int)(e / 2)]++;
        }
        int peak = 0;
        for (int i = 1; i < 76; i++) if (bins[i] > bins[peak]) peak = i;
        int valley = peak;
        for (int i = peak + 1; i < 76; i++)
            if (bins[i] < bins[peak] * 0.08f) { valley = i; break; }
        d.tol = std::min(60.f, std::max(12.f, valley * 2.f + 14.f));
        d.fea = std::max(10.f, d.tol * 0.6f);
    } else if (d.mode == 1 || d.mode == 2) {
        d.tol = 12; d.fea = 26; d.fill = 0;           // MODEDEF blue / green
    } else {
        // a dark backdrop always swallows eyes and mouths: fill by default
        d.tol = 30; d.fea = 22; d.fill = 14;          // MODEDEF black
    }
    return d;
}

static void setStaticUniforms(App *a);

/** Renders one small frame, reads it back and applies what it finds. */
static void runDetect(App *a, JNIEnv *env, const float *texM) {
    initAnalysis(a);
    if (!a->anaProg) return;

    // left eye, central 70%, matching the web player's sample window
    const std::string ster = cfgs(a, "stereo", "lr");
    float x0 = 0.15f, y0 = 0.15f, w = 0.70f, h = 0.70f;
    if (ster == "lr")      { x0 = 0.075f; w = 0.35f; }
    else if (ster == "tb") { y0 = 0.075f; h = 0.35f; }

    GLint vp[4]; glGetIntegerv(GL_VIEWPORT, vp);
    glBindFramebuffer(GL_FRAMEBUFFER, a->anaFbo);
    glViewport(0, 0, a->anaW, a->anaH);
    glDisable(GL_BLEND);
    glUseProgram(a->anaProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, a->tex);
    glUniform1i(glGetUniformLocation(a->anaProg, "uTex"), 0);
    glUniformMatrix4fv(glGetUniformLocation(a->anaProg, "uTexM"), 1, GL_FALSE, texM);
    glUniform4f(glGetUniformLocation(a->anaProg, "uCrop"), x0, y0, w, h);
    const GLint ap = glGetAttribLocation(a->anaProg, "aP");
    glBindBuffer(GL_ARRAY_BUFFER, a->anaVbo);
    glEnableVertexAttribArray(ap);
    glVertexAttribPointer(ap, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    std::vector<uint8_t> px((size_t)a->anaW * a->anaH * 4);
    glReadPixels(0, 0, a->anaW, a->anaH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(vp[0], vp[1], vp[2], vp[3]);

    Detection d = analyse(px, a->anaW, a->anaH);
    if (!d.valid) return;
    d.pos = a->mediaPosMs;

    /* Debug builds dump one real sample, so the driver's YUV->RGB can be
       compared against a reference frame of the same position decoded by
       ffmpeg. Guessing at range and matrix is how colour bugs become
       permanent; this makes the difference measurable. */
    if (!a->dumpedSample && cfgf(a, "dump", 0) > 0) {
        a->dumpedSample = true;
        char path[256];
        std::snprintf(path, sizeof path,
                      "/sdcard/Android/data/com.walkerpad.vrkey/files/sample_%.0f.rgba",
                      d.pos);
        if (FILE *f = std::fopen(path, "wb")) {
            std::fwrite(px.data(), 1, px.size(), f);
            std::fclose(f);
            LOGI("dumped %dx%d sample at %.0f ms -> %s", a->anaW, a->anaH, d.pos, path);
        } else {
            LOGE("could not write %s", path);
        }
    }
    if (d.retry) {
        // a fade or a title card: look again shortly, do not spend a mark
        a->nextSampleAt = a->mediaPosMs + 2000.f;
        LOGI("detect: frame at %.0fs is %.0f%% black, looking again in 2s",
             d.pos / 1000, d.blackFrac * 100);
        return;
    }
    a->schedIdx++;
    a->nextSampleAt = sampleMark(a->schedIdx);

    /* One frame is not enough: measured on this library, two of seven files
       classify differently at 180 s and 600 s, because a cluster that is tight
       in one shot spreads out in another. Pool the readings and go with the
       majority, preferring those past the lead-in once there are enough. */
    a->dets.push_back(d);

    std::vector<Detection> pool;
    for (const auto &e : a->dets) if (e.pos >= 20000.f) pool.push_back(e);
    if (pool.size() < 3) {
        /* A remembered verdict from the same folder beats a single early
           reading, so do not let one frame overrule it; with nothing
           remembered, one reading is still better than no key at all. */
        if (a->hasPrior) return;
        pool = a->dets;
    }
    else if (!a->settled) {
        a->settled = true;
        a->detected = true;
        LOGI("detect: past the lead-in, settling on %d readings from %.0fs on",
             (int)pool.size(), pool.front().pos / 1000);
    }

    int count[5] = {0, 0, 0, 0, 0};                  // index 0 = "none"
    for (const auto &e : pool) count[e.mode + 1]++;
    int bestIdx = 0;
    for (int i = 1; i < 5; i++) if (count[i] > count[bestIdx]) bestIdx = i;
    const int bestMode = bestIdx - 1;

    std::vector<Detection> agree;
    for (const auto &e : pool) if (e.mode == bestMode) agree.push_back(e);
    auto med = [&](float Detection::*f) {
        std::vector<float> v;
        for (const auto &e : agree) v.push_back(e.*f);
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    Detection use = agree[agree.size() / 2];
    use.tol = med(&Detection::tol);
    use.fea = med(&Detection::fea);

    // only disturb the picture when the verdict actually changes
    const bool same = use.mode == a->appliedMode &&
                      std::fabs(use.tol - a->appliedTol) < 0.5f &&
                      std::fabs(use.fea - a->appliedFea) < 0.5f &&
                      std::fabs(use.key[0] - a->appliedKey[0]) < 1.5f &&
                      std::fabs(use.key[1] - a->appliedKey[1]) < 1.5f &&
                      std::fabs(use.key[2] - a->appliedKey[2]) < 1.5f;
    if (same) return;
    a->appliedMode = use.mode;
    a->appliedTol = use.tol; a->appliedFea = use.fea;
    for (int i = 0; i < 3; i++) a->appliedKey[i] = use.key[i];
    const Detection dd = use;
    const char *names[] = {"dist", "blue", "green", "black"};
    LOGI("detect: mode=%s key=%.0f,%.0f,%.0f tol=%.0f fea=%.0f "
         "(dom=%.2f black=%.2f blue=%.2f green=%.2f spread=%.0f)",
         dd.mode < 0 ? "none" : names[dd.mode], dd.key[0], dd.key[1], dd.key[2],
         dd.tol, dd.fea, dd.domShare, dd.blackFrac, dd.blueFrac, dd.greenFrac,
         dd.spread);

    char buf[64];
    if (dd.mode < 0) {
        a->cfg["keyon"] = "0";                    // ordinary VR: show it as shot
    } else {
        a->cfg["keyon"] = "1";
        a->cfg["mode"] = names[dd.mode];
        std::snprintf(buf, sizeof buf, "%.0f", dd.tol); a->cfg["tol"] = buf;
        std::snprintf(buf, sizeof buf, "%.0f", dd.fea);  a->cfg["fea"]  = buf;
        std::snprintf(buf, sizeof buf, "%.0f", dd.fill); a->cfg["fill"] = buf;
        if (dd.mode == 0) {
            std::snprintf(buf, sizeof buf, "%.0f,%.0f,%.0f",
                          dd.key[0], dd.key[1], dd.key[2]);
            a->cfg["key"] = buf;
        }
    }
    setStaticUniforms(a);

    if (a->midDetected) {
        jstring m = env->NewStringUTF(dd.mode < 0 ? "none" : names[dd.mode]);
        env->CallVoidMethod(a->activity, a->midDetected, m, (jfloat)dd.key[0],
                            (jfloat)dd.key[1], (jfloat)dd.key[2],
                            (jfloat)dd.tol, (jfloat)dd.fea,
                            (jboolean)a->settled);
        env->DeleteLocalRef(m);
    }
}

static void setStaticUniforms(App *a) {
    // these locations belong to the main program; the detector calls this
    // with its own program bound, so never assume the caller's state
    glUseProgram(a->prog);
    const std::string proj = cfgs(a, "proj", "eq180");
    const std::string ster = cfgs(a, "stereo", "lr");
    const std::string mode = cfgs(a, "mode", "auto");

    int uProj = proj == "fisheye180" ? 0 : proj == "eq360" ? 2 : proj == "flat" ? 3 : 1;
    int uStereo = ster == "tb" ? 1 : ster == "mono" ? 2 : 0;
    int uMode = mode == "blue" ? 1 : mode == "green" ? 2 : mode == "black" ? 3 : 0;

    float kr = 110, kg = 143, kb = 175;
    std::sscanf(cfgs(a, "key", "110,143,175").c_str(), "%f,%f,%f", &kr, &kg, &kb);
    int keyChan = uMode == 1 ? 2 : uMode == 2 ? 1 : (kb >= kr && kb >= kg) ? 2 : (kg >= kr) ? 1 : 0;

    const float tw = cfgf(a, "tw", 8192), th = cfgf(a, "th", 4096);

    glUseProgram(a->prog);
    glUniform1i(a->u["uProj"], uProj);
    glUniform1i(a->u["uStereo"], uStereo);
    glUniform1i(a->u["uMode"], uMode);
    glUniform1i(a->u["uKeyChan"], keyChan);
    glUniform1i(a->u["uOut"], cfgs(a, "out", "alpha") == "black" ? 1 : 0);
    glUniform1i(a->u["uKeyOn"], (int)cfgf(a, "keyon", 1));
    glUniform1i(a->u["uTest"], (int)cfgf(a, "test", 0));
    glUniform1i(a->u["uVideoOn"], a->playing ? 1 : 0);
    glUniform1f(a->u["uDim"], cfgf(a, "dim", 25.0f) / 100.0f);   // slider is 0-100
    glUniform1i(a->u["uFlipV"], (int)cfgf(a, "flipv", 0));
    glUniform3f(a->u["uKey"], kr, kg, kb);
    glUniform1f(a->u["uTol"], cfgf(a, "tol", 40));
    glUniform1f(a->u["uFea"], cfgf(a, "fea", 20));
    glUniform1f(a->u["uEro"], cfgf(a, "ero", 0));
    glUniform1f(a->u["uDes"], cfgf(a, "des", 60) / 100.0f);
    glUniform1f(a->u["uAA"], cfgf(a, "aa", 1.5f));
    glUniform1f(a->u["uFill"], cfgf(a, "fill", 0) / 1000.0f);
    glUniform1f(a->u["uZoom"], cfgf(a, "zoom", 1));
    glUniform2f(a->u["uTexel"], 1.0f / tw, 1.0f / th);
    LOGI("proj=%d stereo=%d mode=%d chan=%d key=%.0f,%.0f,%.0f tol=%.0f",
         uProj, uStereo, uMode, keyChan, kr, kg, kb, cfgf(a, "tol", 40));
}

static void handleEvents(App *a) {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (true) {
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
        if (xrPollEvent(a->instance, &ev) != XR_SUCCESS) return;
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto *e = (XrEventDataSessionStateChanged *)&ev;
            a->state = e->state;
            LOGI("session state %d", (int)a->state);
            if (a->state == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_SUCCEEDED(xrBeginSession(a->session, &bi))) a->running = true;
            } else if (a->state == XR_SESSION_STATE_STOPPING) {
                a->running = false;
                xrEndSession(a->session);
            } else if (a->state == XR_SESSION_STATE_EXITING ||
                       a->state == XR_SESSION_STATE_LOSS_PENDING) {
                a->quit = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            a->quit = true;
        }
    }
}

// ------------------------------------------------------------------- JNI

extern "C" JNIEXPORT jlong JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeCreate(JNIEnv *env, jobject thiz,
                                                   jobject activity, jstring jcfg) {
    auto *a = new App();
    env->GetJavaVM(&a->vm);
    a->activity = env->NewGlobalRef(activity);
    jclass cls = env->GetObjectClass(activity);
    a->midTexReady  = env->GetMethodID(cls, "onGlTextureReady", "(I)V");
    a->midUpdateTex = env->GetMethodID(cls, "updateTexture", "([F)Z");
    a->midPanelSurface = env->GetMethodID(cls, "onPanelSurface", "(Landroid/view/Surface;)V");
    a->midPanelTouch   = env->GetMethodID(cls, "onPanelTouch", "(FFI)V");
    a->midCursor       = env->GetMethodID(cls, "onPanelCursor", "(FFZF)V");
    a->midScroll       = env->GetMethodID(cls, "onPanelStick", "(FFF)V");
    a->midBack         = env->GetMethodID(cls, "onVrBack", "()V");
    a->midDetected     = env->GetMethodID(cls, "onDetected", "(Ljava/lang/String;FFFFFZ)V");
    a->midAButton      = env->GetMethodID(cls, "onAButton", "()V");
    a->midStopVideo    = env->GetMethodID(cls, "stopPlayback", "()V");
    a->texMat = (jfloatArray)env->NewGlobalRef(env->NewFloatArray(16));

    const char *c = env->GetStringUTFChars(jcfg, nullptr);
    std::string s(c ? c : ""), item;
    env->ReleaseStringUTFChars(jcfg, c);
    size_t pos;
    while (!s.empty()) {
        pos = s.find(';');
        item = s.substr(0, pos);
        size_t eq = item.find('=');
        if (eq != std::string::npos) a->cfg[item.substr(0, eq)] = item.substr(eq + 1);
        if (pos == std::string::npos) break;
        s = s.substr(pos + 1);
    }

    PFN_xrInitializeLoaderKHR initLoader = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *)&initLoader);
    if (initLoader) {
        XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        li.applicationVM = a->vm;
        li.applicationContext = a->activity;
        initLoader((const XrLoaderInitInfoBaseHeaderKHR *)&li);
    }

    const char *exts[] = { XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                           XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
                           XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME,
                           XR_BD_CONTROLLER_INTERACTION_EXTENSION_NAME };
    XrInstanceCreateInfoAndroidKHR ai{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    ai.applicationVM = a->vm; ai.applicationActivity = a->activity;
    XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
    ici.next = &ai;
    ici.enabledExtensionCount = sizeof(exts) / sizeof(exts[0]);
    ici.enabledExtensionNames = exts;
    std::strncpy(ici.applicationInfo.applicationName, "vrkey", XR_MAX_APPLICATION_NAME_SIZE - 1);
    ici.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    if (XR_FAILED(xrCreateInstance(&ici, &a->instance))) { LOGE("xrCreateInstance"); delete a; return 0; }

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (XR_FAILED(xrGetSystem(a->instance, &sgi, &a->system))) { LOGE("xrGetSystem"); delete a; return 0; }
    LOGI("native create ok");
    return (jlong)a;
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeRun(JNIEnv *env, jobject thiz, jlong handle) {
    auto *a = (App *)handle;
    if (!a) return;
    if (!initGl(a) || !initXrSession(a)) { LOGE("init failed"); return; }
    setStaticUniforms(a);
    initInput(a);
    initPanel(a, env);

    env->CallVoidMethod(a->activity, a->midTexReady, (jint)a->tex);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }

    float texM[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    uint64_t frames = 0;

    while (!a->quit) {
        handleEvents(a);
        if (!a->running) { usleep(20000); continue; }

        XrFrameWaitInfo fwi{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        if (XR_FAILED(xrWaitFrame(a->session, &fwi, &fs))) break;
        XrFrameBeginInfo fbi{XR_TYPE_FRAME_BEGIN_INFO};
        xrBeginFrame(a->session, &fbi);

        pumpInput(a, env, fs.predictedDisplayTime, fs.predictedDisplayTime);
        if (a->midCursor)
            env->CallVoidMethod(a->activity, a->midCursor, a->cursorX, a->cursorY,
                                (jboolean)a->cursorOn, (jfloat)a->dwellProgress);
        if (!g_pending.empty() || a->playing != a->lastPlaying || g_cfgDirty) {
            g_cfgDirty = false;
            setStaticUniforms(a);
            g_pending.clear();
            a->lastPlaying = a->playing;
        }

        std::vector<XrCompositionLayerProjectionView> projViews;
        XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        bool drew = false;

        if (fs.shouldRender) {
            XrViewState vs{XR_TYPE_VIEW_STATE};
            uint32_t vn = 0;
            std::vector<XrView> views(a->viewCfgs.size(), {XR_TYPE_VIEW});
            XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
            vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            vli.displayTime = fs.predictedDisplayTime;
            vli.space = a->space;
            if (XR_SUCCEEDED(xrLocateViews(a->session, &vli, &vs, views.size(), &vn, views.data())) &&
                (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {

                if (!a->anchored) anchorPanel(a, views[0].pose);
                a->headPose = views[0].pose;
                a->headValid = true;

                jboolean fresh = env->CallBooleanMethod(a->activity, a->midUpdateTex, a->texMat);
                if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
                if (fresh) {
                    env->GetFloatArrayRegion(a->texMat, 0, 16, texM);
                    if (!a->loggedTexM) {
                        a->loggedTexM = true;
                        LOGI("uTexM row0 %.2f %.2f %.2f %.2f", texM[0], texM[4], texM[8], texM[12]);
                        LOGI("uTexM row1 %.2f %.2f %.2f %.2f", texM[1], texM[5], texM[9], texM[13]);
                    }
                }

                if (fresh && a->playing && a->autoKey &&
                    a->mediaPosMs >= a->nextSampleAt) {
                    runDetect(a, env, texM);
                }

                projViews.resize(vn);
                for (uint32_t i = 0; i < vn; i++) {
                    drawEye(a, (int)i, views[i], texM);
                    projViews[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                    projViews[i].pose = views[i].pose;
                    projViews[i].fov = views[i].fov;
                    projViews[i].subImage.swapchain = a->swaps[i].handle;
                    projViews[i].subImage.imageRect.offset = {0, 0};
                    projViews[i].subImage.imageRect.extent = {(int32_t)a->swaps[i].w,
                                                              (int32_t)a->swaps[i].h};
                }
                layer.space = a->space;
                layer.viewCount = (uint32_t)projViews.size();
                layer.views = projViews.data();
                layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                drew = true;
                if ((frames++ % 300) == 0) LOGI("frame %llu", (unsigned long long)frames);
            }
        }

        // video underneath, menu on top; either may be absent
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        quad.space = a->space;
        quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        quad.subImage.swapchain = a->panelSwap;
        quad.subImage.imageRect.offset = {0, 0};
        quad.subImage.imageRect.extent = {a->panelW, a->panelH};
        quad.subImage.imageArrayIndex = 0;
        quad.pose = panelPose(a);
        quad.size = {a->panelMetres,
                     a->panelMetres * (float)a->panelH / (float)a->panelW};

        std::vector<const XrCompositionLayerBaseHeader *> layers;
        if (drew) layers.push_back((const XrCompositionLayerBaseHeader *)&layer);
        if (a->panelVisible && a->panelSwap)
            layers.push_back((const XrCompositionLayerBaseHeader *)&quad);

        XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
        fei.displayTime = fs.predictedDisplayTime;
        fei.environmentBlendMode = a->blend;
        fei.layerCount = (uint32_t)layers.size();
        fei.layers = layers.empty() ? nullptr : layers.data();
        xrEndFrame(a->session, &fei);
    }
    LOGI("render loop ended");
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeSetPlaying(JNIEnv *, jobject, jlong handle, jboolean on) {
    auto *a = (App *)handle;
    if (!a) return;
    a->playing = on;
    LOGI("video layer %s", on ? "on" : "off");
    if (on) {
        /* Re-measure for every file. Several attempts, because the first
           frames are often a fade or a title card, and one bad frame must
           not set the key for the whole film. */
        a->autoKey = cfgs(a, "mode", "auto") == "auto";
        a->detected = false;
        a->settled = false;
        a->schedIdx = 0;
        a->nextSampleAt = sampleMark(0);
        a->appliedMode = -2;
        a->dumpedSample = false;
        a->dets.clear();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeRedetect(JNIEnv *, jobject, jlong handle) {
    auto *a = (App *)handle;
    if (!a) return;
    a->autoKey = true;
    a->detected = false;
    a->settled = false;
    a->schedIdx = 0;
    a->nextSampleAt = 0;            // measure right where we are now
    a->appliedMode = -2;
    a->dets.clear();
    LOGI("re-detect requested");
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeRecenter(JNIEnv *, jobject, jlong handle) {
    auto *a = (App *)handle;
    if (a) { a->anchored = false; LOGI("recenter requested"); }
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeShowPanel(JNIEnv *, jobject, jlong handle, jboolean on) {
    auto *a = (App *)handle;
    if (a) a->panelVisible = on;
}

/* Live keying tweaks from the UI. The GL context belongs to the render thread,
   so the value is stashed and applied there rather than set from the caller. */
extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeSetFloat(JNIEnv *env, jobject, jlong handle,
                                                     jstring jname, jfloat v) {
    auto *a = (App *)handle;
    if (!a) return;
    const char *n = env->GetStringUTFChars(jname, nullptr);
    if (n) { a->cfg[n] = std::to_string(v); g_pending[n] = v; }
    env->ReleaseStringUTFChars(jname, n);
}

/* Per-file settings the filename implies: projection, stereo packing, and
   whether this is AR/passthrough content at all. Applied on the GL thread. */
extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeSetPos(JNIEnv *, jobject, jlong handle,
                                                  jfloat ms) {
    auto *a = (App *)handle;
    if (a) a->mediaPosMs = ms;
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeSetConf(JNIEnv *env, jobject, jlong handle,
                                                   jstring jk, jstring jv) {
    auto *a = (App *)handle;
    if (!a) return;
    const char *k = env->GetStringUTFChars(jk, nullptr);
    const char *v = env->GetStringUTFChars(jv, nullptr);
    if (k && v) {
        if (std::string(k) == "prior") a->hasPrior = std::string(v) == "1";
        else { a->cfg[k] = v; g_cfgDirty = true; }
        LOGI("conf %s=%s", k, v);
    }
    if (k) env->ReleaseStringUTFChars(jk, k);
    if (v) env->ReleaseStringUTFChars(jv, v);
}

extern "C" JNIEXPORT void JNICALL
Java_com_walkerpad_vrkey_MainActivity_nativeDestroy(JNIEnv *env, jobject thiz, jlong handle) {
    auto *a = (App *)handle;
    if (!a) return;
    a->quit = true;
    for (auto &s : a->swaps) if (s.handle) xrDestroySwapchain(s.handle);
    if (a->space) xrDestroySpace(a->space);
    if (a->session) xrDestroySession(a->session);
    if (a->instance) xrDestroyInstance(a->instance);
    if (a->activity) env->DeleteGlobalRef(a->activity);
    if (a->texMat) env->DeleteGlobalRef(a->texMat);
    delete a;
}
