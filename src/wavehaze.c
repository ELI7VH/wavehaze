/* ═══════════════════════════════════════════════════════════════
   wavehaze — GLSL audio visualizer + AI shader chat
   Reads audio via WHIP (WaveHaze Input Protocol) shared memory,
   renders Shadertoy-style fragment shaders, hot-reloads on file
   change, and connects to codewave for natural-language shader editing.
   ═══════════════════════════════════════════════════════════════ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>
#include <io.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <SDL.h>
#include <GL/gl.h>

#include "font5x7.h"

/* ── GL 3.3 types & constants ──────────────────────────────── */

typedef char      GLchar;
typedef ptrdiff_t GLsizeiptr;

#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER    0x8B30
#define GL_VERTEX_SHADER      0x8B31
#define GL_COMPILE_STATUS     0x8B81
#define GL_LINK_STATUS        0x8B82
#define GL_INFO_LOG_LENGTH    0x8B84
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0           0x84C0
#endif
#ifndef GL_R32F
#define GL_R32F               0x822E
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE      0x812F
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER       0x8892
#define GL_STATIC_DRAW        0x88E4
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER            0x8D40
#define GL_COLOR_ATTACHMENT0      0x8CE0
#define GL_FRAMEBUFFER_COMPLETE   0x8CD5
#define GL_DRAW_FRAMEBUFFER       0x8CA9
#define GL_READ_FRAMEBUFFER       0x8CA8
#endif
#ifndef GL_TEXTURE1
#define GL_TEXTURE1               0x84C1
#endif
#ifndef GL_TEXTURE2
#define GL_TEXTURE2               0x84C2
#endif
#ifndef GL_TEXTURE3
#define GL_TEXTURE3               0x84C3
#endif
#ifndef GL_TEXTURE4
#define GL_TEXTURE4               0x84C4
#endif
#ifndef GL_RED
#define GL_RED                    0x1903
#endif

/* ── GL 3.3 function pointers ──────────────────────────────── */

#define GLFN(ret, name, args) \
    typedef ret (APIENTRY *PFN_##name) args; \
    static PFN_##name name##_ = NULL;

GLFN(GLuint, glCreateShader,     (GLenum))
GLFN(void,   glDeleteShader,     (GLuint))
GLFN(void,   glShaderSource,     (GLuint, GLsizei, const GLchar *const*, const GLint*))
GLFN(void,   glCompileShader,    (GLuint))
GLFN(void,   glGetShaderiv,      (GLuint, GLenum, GLint*))
GLFN(void,   glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))
GLFN(GLuint, glCreateProgram,    (void))
GLFN(void,   glDeleteProgram,    (GLuint))
GLFN(void,   glAttachShader,     (GLuint, GLuint))
GLFN(void,   glLinkProgram,      (GLuint))
GLFN(void,   glUseProgram,       (GLuint))
GLFN(void,   glGetProgramiv,     (GLuint, GLenum, GLint*))
GLFN(void,   glGetProgramInfoLog,(GLuint, GLsizei, GLsizei*, GLchar*))
GLFN(GLint,  glGetUniformLocation,(GLuint, const GLchar*))
GLFN(void,   glUniform1i,        (GLint, GLint))
GLFN(void,   glUniform1f,        (GLint, GLfloat))
GLFN(void,   glUniform2f,        (GLint, GLfloat, GLfloat))
GLFN(void,   glGenVertexArrays,  (GLsizei, GLuint*))
GLFN(void,   glDeleteVertexArrays,(GLsizei, const GLuint*))
GLFN(void,   glBindVertexArray,  (GLuint))
GLFN(void,   glGenBuffers,       (GLsizei, GLuint*))
GLFN(void,   glDeleteBuffers,    (GLsizei, const GLuint*))
GLFN(void,   glBindBuffer,       (GLenum, GLuint))
GLFN(void,   glBufferData,       (GLenum, GLsizeiptr, const void*, GLenum))
GLFN(void,   glVertexAttribPointer,(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))
GLFN(void,   glEnableVertexAttribArray,(GLuint))
GLFN(void,   glActiveTexture,    (GLenum))
GLFN(void,   glGenFramebuffers,  (GLsizei, GLuint*))
GLFN(void,   glDeleteFramebuffers,(GLsizei, const GLuint*))
GLFN(void,   glBindFramebuffer,  (GLenum, GLuint))
GLFN(void,   glFramebufferTexture2D,(GLenum, GLenum, GLenum, GLuint, GLint))
GLFN(GLenum, glCheckFramebufferStatus,(GLenum))
GLFN(void,   glBlitFramebuffer,  (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLuint, GLenum))

static int gl_load_all(void)
{
    HMODULE gl32 = GetModuleHandleA("opengl32.dll");
    #define LOAD(fn) do { \
        fn##_ = (PFN_##fn)wglGetProcAddress(#fn); \
        if (!fn##_ && gl32) fn##_ = (PFN_##fn)GetProcAddress(gl32, #fn); \
        if (!fn##_) { fprintf(stderr, "GL load failed: %s\n", #fn); return -1; } \
    } while(0)

    LOAD(glCreateShader);     LOAD(glDeleteShader);
    LOAD(glShaderSource);     LOAD(glCompileShader);
    LOAD(glGetShaderiv);      LOAD(glGetShaderInfoLog);
    LOAD(glCreateProgram);    LOAD(glDeleteProgram);
    LOAD(glAttachShader);     LOAD(glLinkProgram);
    LOAD(glUseProgram);       LOAD(glGetProgramiv);
    LOAD(glGetProgramInfoLog);LOAD(glGetUniformLocation);
    LOAD(glUniform1i);        LOAD(glUniform1f);
    LOAD(glUniform2f);        LOAD(glGenVertexArrays);
    LOAD(glDeleteVertexArrays);LOAD(glBindVertexArray);
    LOAD(glGenBuffers);       LOAD(glDeleteBuffers);
    LOAD(glBindBuffer);       LOAD(glBufferData);
    LOAD(glVertexAttribPointer);LOAD(glEnableVertexAttribArray);
    LOAD(glActiveTexture);
    LOAD(glGenFramebuffers);  LOAD(glDeleteFramebuffers);
    LOAD(glBindFramebuffer);  LOAD(glFramebufferTexture2D);
    LOAD(glCheckFramebufferStatus);
    LOAD(glBlitFramebuffer);
    #undef LOAD
    return 0;
}

/* Convenience: redirect plain names to loaded pointers */
#define glCreateShader      glCreateShader_
#define glDeleteShader      glDeleteShader_
#define glShaderSource      glShaderSource_
#define glCompileShader     glCompileShader_
#define glGetShaderiv       glGetShaderiv_
#define glGetShaderInfoLog  glGetShaderInfoLog_
#define glCreateProgram     glCreateProgram_
#define glDeleteProgram     glDeleteProgram_
#define glAttachShader      glAttachShader_
#define glLinkProgram       glLinkProgram_
#define glUseProgram        glUseProgram_
#define glGetProgramiv      glGetProgramiv_
#define glGetProgramInfoLog glGetProgramInfoLog_
#define glGetUniformLocation glGetUniformLocation_
#define glUniform1i         glUniform1i_
#define glUniform1f         glUniform1f_
#define glUniform2f         glUniform2f_
#define glGenVertexArrays   glGenVertexArrays_
#define glDeleteVertexArrays glDeleteVertexArrays_
#define glBindVertexArray   glBindVertexArray_
#define glGenBuffers        glGenBuffers_
#define glDeleteBuffers     glDeleteBuffers_
#define glBindBuffer        glBindBuffer_
#define glBufferData        glBufferData_
#define glVertexAttribPointer glVertexAttribPointer_
#define glEnableVertexAttribArray glEnableVertexAttribArray_
#define glActiveTexture     glActiveTexture_
#define glGenFramebuffers   glGenFramebuffers_
#define glDeleteFramebuffers glDeleteFramebuffers_
#define glBindFramebuffer   glBindFramebuffer_
#define glFramebufferTexture2D glFramebufferTexture2D_
#define glCheckFramebufferStatus glCheckFramebufferStatus_
#define glBlitFramebuffer   glBlitFramebuffer_

/* ── Built-in system audio capture (fallback) ──────────────── */

#include "audio_capture.h"

static AudioCapture builtin_audio = {0};
static int          use_builtin_audio = 0;  /* 1 = no WHIP, using system loopback */

/* ── Video looper ──────────────────────────────────────────── */

#include "video_looper.h"

static VidLoop      vid_loop = {0};
static int          vidloop_enabled = 0;    /* activated via chat command */
static GLuint       vidloop_tex = 0;        /* iChannel3 when looping */

/* ── Vision input (hand tracking, pose, segmentation) ──────── */

#include "vision.h"

static HANDLE   vision_shm_handle = NULL;
static void    *vision_base       = NULL;
static int64_t  vision_seq        = -1;
static int      vision_active     = 0;
static GLuint   mask_tex          = 0;      /* iChannel4: segmentation mask */

/* ── WHIP shared memory reader ─────────────────────────────── */

#include "whip.h"

static HANDLE   whip_shm_handle = NULL;
static void    *whip_base       = NULL;
static int64_t  whip_seq        = -1;
static float    shm_buf[WHIP_PCM_CAPACITY * 2];
static int      shm_frames      = 0;
static int      whip_has_bands   = 0;   /* 1 if connector provides Tier 1 */
static char     whip_source[32]  = "";

static int shm_open(void) {
    whip_base = whip_open(&whip_shm_handle);
    if (!whip_base) return -1;
    if (!whip_valid(whip_base)) {
        whip_close(whip_base, whip_shm_handle);
        whip_base = NULL; whip_shm_handle = NULL;
        return -1;
    }
    WhipHeader *hdr = whip_header(whip_base);
    strncpy(whip_source, hdr->source_name, 31);
    whip_has_bands = (hdr->tier >= 1);
    fprintf(stderr, "WHIP connected: %s (%d Hz, tier %d)\n",
            whip_source, hdr->sample_rate, hdr->tier);
    return 0;
}

static int shm_poll(void) {
    if (!whip_base) return 0;
    WhipHeader *hdr = whip_header(whip_base);
    if (hdr->magic != WHIP_MAGIC) {
        /* connector died */
        whip_close(whip_base, whip_shm_handle);
        whip_base = NULL; whip_shm_handle = NULL;
        return 0;
    }
    int64_t seq = hdr->sequence;
    if (seq == whip_seq) return 0;
    whip_seq = seq;

    /* Read PCM from ring buffer */
    float *pcm = whip_pcm(whip_base);
    int cap = hdr->pcm_capacity;
    int n = hdr->pcm_frames;
    int pos = hdr->pcm_write_pos;
    if (n > cap) n = cap;
    if (n > WHIP_PCM_CAPACITY) n = WHIP_PCM_CAPACITY;

    /* Copy from ring buffer (samples end at pos) */
    int start = (pos - n + cap) % cap;
    for (int i = 0; i < n; i++) {
        int idx = ((start + i) % cap) * 2;
        shm_buf[i * 2]     = pcm[idx];
        shm_buf[i * 2 + 1] = pcm[idx + 1];
    }
    shm_frames = n;

    /* Update tier */
    whip_has_bands = (hdr->tier >= 1);
    return 1;
}

static void shm_close(void) {
    if (whip_base) whip_close(whip_base, whip_shm_handle);
    whip_base = NULL; whip_shm_handle = NULL;
}

/* ── Vision shared memory reader ───────────────────────────── */

static int vis_open(void) {
    vision_base = vision_open(&vision_shm_handle);
    if (!vision_base) return -1;
    if (!vision_valid(vision_base)) {
        vision_close(vision_base, vision_shm_handle);
        vision_base = NULL; vision_shm_handle = NULL;
        return -1;
    }
    VisionHeader *hdr = vision_header(vision_base);
    fprintf(stderr, "Vision connected: %s (features=0x%x)\n",
            hdr->source_name, hdr->features);
    vision_active = 1;
    return 0;
}

static int vis_poll(void) {
    if (!vision_base) return 0;
    VisionHeader *hdr = vision_header(vision_base);
    if (hdr->magic != VISION_MAGIC) {
        vision_close(vision_base, vision_shm_handle);
        vision_base = NULL; vision_shm_handle = NULL;
        vision_active = 0;
        return 0;
    }
    int64_t seq = hdr->sequence;
    if (seq == vision_seq) return 0;
    vision_seq = seq;
    return 1;
}

static void vis_close(void) {
    if (vision_base) vision_close(vision_base, vision_shm_handle);
    vision_base = NULL; vision_shm_handle = NULL;
    vision_active = 0;
}

/* ── FFT (512-point Cooley-Tukey) ──────────────────────────── */

#define FFT_N 512

static void fft(float *re, float *im, int n)
{
    /* Bit-reversal permutation */
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        while (j & bit) { j ^= bit; bit >>= 1; }
        j ^= bit;
        if (i < j) {
            float t;
            t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    /* Butterfly */
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -6.28318530718f / (float)len;
        float wn_r = cosf(ang), wn_i = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float wr = 1.0f, wi = 0.0f;
            for (int j = 0; j < len / 2; j++) {
                int a = i + j, b = i + j + len / 2;
                float tr = re[b]*wr - im[b]*wi;
                float ti = re[b]*wi + im[b]*wr;
                re[b] = re[a] - tr;  im[b] = im[a] - ti;
                re[a] += tr;          im[a] += ti;
                float tmp = wr;
                wr = tmp*wn_r - wi*wn_i;
                wi = tmp*wn_i + wi*wn_r;
            }
        }
    }
}

/* ── Audio processing ──────────────────────────────────────── */

static float wave_data[FFT_N];
static float fft_smooth[FFT_N];
static float tex_data[FFT_N * 2];
static float au_bass, au_mid, au_high, au_peak, au_rms;

static void process_audio(const float *stereo, int frames)
{
    /* Mono downmix → FFT_N samples */
    for (int i = 0; i < FFT_N; i++) {
        int s = i * frames / FFT_N;
        if (s >= frames) s = frames - 1;
        wave_data[i] = (stereo[s*2] + stereo[s*2+1]) * 0.5f;
    }

    /* FFT */
    float re[FFT_N], im[FFT_N];
    for (int i = 0; i < FFT_N; i++) { re[i] = wave_data[i]; im[i] = 0; }
    fft(re, im, FFT_N);

    /* Magnitude → log scale 0..1, smoothed */
    for (int i = 0; i < FFT_N / 2; i++) {
        float mag = sqrtf(re[i]*re[i] + im[i]*im[i]) / (FFT_N * 0.5f);
        float db  = 20.0f * log10f(mag + 1e-10f);
        float v   = (db + 60.0f) / 60.0f;
        if (v < 0) v = 0; if (v > 1) v = 1;
        fft_smooth[i] *= 0.85f;
        if (v > fft_smooth[i]) fft_smooth[i] = v;
    }

    /* Band energies — use Tier 1 bands if available, else compute */
    if (whip_has_bands && whip_base) {
        WhipBands *bands = whip_bands(whip_base);
        au_bass = bands->bass;
        au_mid  = bands->mid;
        au_high = bands->high;
        au_peak = bands->peak;
        au_rms  = bands->rms;
    } else {
        float bass = 0, mid = 0, high = 0, peak = 0, rms = 0;
        for (int i = 0; i < FFT_N / 2; i++) {
            float v = fft_smooth[i];
            if      (i < 3)   bass += v;
            else if (i < 22)  mid  += v;
            else               high += v;
        }
        au_bass = bass / 3.0f;
        au_mid  = mid  / 19.0f;
        au_high = high / (FFT_N / 2.0f - 22.0f);
        for (int i = 0; i < FFT_N; i++) {
            float a = fabsf(wave_data[i]);
            if (a > peak) peak = a;
            rms += wave_data[i] * wave_data[i];
        }
        au_peak = peak;
        au_rms  = sqrtf(rms / FFT_N);
    }

    /* Pack texture: row 0 = waveform, row 1 = FFT */
    for (int i = 0; i < FFT_N; i++) {
        tex_data[i]         = wave_data[i];
        tex_data[FFT_N + i] = (i < FFT_N / 2) ? fft_smooth[i] : 0;
    }
}

/* ── Shader management ─────────────────────────────────────── */

static char shader_path[512] = "default.glsl";
static time_t shader_mtime   = 0;
static GLuint viz_prog = 0, ovl_prog = 0;
static GLuint audio_tex = 0, ovl_tex = 0, cam_tex = 0;
static GLuint vao = 0, vbo = 0;

/* Webcam */
#include "webcam.h"
static WebcamCtx webcam = {0};
static int       webcam_enabled = 0;

/* Ping-pong framebuffers for feedback/trails */
static GLuint fb_fbo[2]  = {0, 0};   /* framebuffer objects */
static GLuint fb_tex[2]  = {0, 0};   /* color attachments (RGBA) */
static int    fb_cur     = 0;        /* which FBO to render into this frame */
static int    fb_w = 0, fb_h = 0;   /* current FBO texture dimensions */

static const char *vert_src =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char *ovl_frag_src =
    "#version 330 core\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uRes;\n"
    "uniform float uOvlH;\n"
    "uniform float uAlpha;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "  if (gl_FragCoord.y >= uOvlH) discard;\n"
    "  vec2 uv = vec2(gl_FragCoord.x / uRes.x, 1.0 - gl_FragCoord.y / uOvlH);\n"
    "  vec4 c = texture(uTex, uv);\n"
    "  fragColor = vec4(c.rgb, c.a * uAlpha);\n"
    "}\n";

static GLuint compile_sh(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "Shader error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint link_prog(GLuint vs, GLuint fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "Link error:\n%s\n", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc(sz + 1);
    fread(buf, 1, sz, f);
    buf[sz] = 0;
    fclose(f);
    return buf;
}

/* Load viz shader from file. Returns 0 on success. */
/* ── Ping-pong FBO setup / resize ────────────────────────── */

static void fb_setup(int w, int h)
{
    if (fb_w == w && fb_h == h && fb_fbo[0]) return;   /* no change */

    /* delete old */
    if (fb_fbo[0]) glDeleteFramebuffers(2, fb_fbo);
    if (fb_tex[0]) glDeleteTextures(2, fb_tex);

    fb_w = w; fb_h = h;

    glGenTextures(2, fb_tex);
    glGenFramebuffers(2, fb_fbo);

    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, fb_tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, fb_fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, fb_tex[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            fprintf(stderr, "FBO %d incomplete!\n", i);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    fb_cur = 0;
    fprintf(stderr, "FBO ping-pong: %dx%d\n", w, h);
}


static int load_viz(void) {
    char *src = read_file(shader_path);
    if (!src) { fprintf(stderr, "Cannot read: %s\n", shader_path); return -1; }
    GLuint vs = compile_sh(GL_VERTEX_SHADER, vert_src);
    if (!vs) { free(src); return -1; }
    GLuint fs = compile_sh(GL_FRAGMENT_SHADER, src);
    free(src);
    if (!fs) { glDeleteShader(vs); return -1; }
    GLuint p = link_prog(vs, fs);
    glDeleteShader(vs); glDeleteShader(fs);
    if (!p) return -1;
    if (viz_prog) glDeleteProgram(viz_prog);
    viz_prog = p;
    struct _stat st;
    if (_stat(shader_path, &st) == 0) shader_mtime = st.st_mtime;
    return 0;
}

static void check_reload(void) {
    struct _stat st;
    if (_stat(shader_path, &st) != 0) return;
    if (st.st_mtime != shader_mtime) {
        fprintf(stderr, "Shader changed, reloading... ");
        if (load_viz() == 0) fprintf(stderr, "OK\n");
        else fprintf(stderr, "FAILED (keeping old)\n");
    }
}

/* ── Chat overlay ──────────────────────────────────────────── */

#define OVL_H        160
#define OVL_MAX_W    3840
#define RGBA(r,g,b,a) ((uint32_t)(r)|((uint32_t)(g)<<8)|((uint32_t)(b)<<16)|((uint32_t)(a)<<24))

static uint32_t ovl_buf[OVL_MAX_W * OVL_H];
static int ovl_w = 0;

typedef struct { uint32_t *buf; int w, h; uint32_t col; } OvlCtx;

static void ovl_put(int x, int y, void *ud) {
    OvlCtx *c = (OvlCtx *)ud;
    if (x >= 0 && x < c->w && y >= 0 && y < c->h)
        c->buf[y * c->w + x] = c->col;
}

static void ovl_text(int x, int y, const char *s, uint32_t col) {
    OvlCtx ctx = { ovl_buf, ovl_w, OVL_H, col };
    font5x7_draw_string(s, x, y, 1, ovl_put, &ctx);
}

static void ovl_rect(int x0, int y0, int w, int h, uint32_t col) {
    for (int y = y0; y < y0 + h && y < OVL_H; y++) {
        if (y < 0) continue;
        for (int x = x0; x < x0 + w && x < ovl_w; x++) {
            if (x < 0) continue;
            ovl_buf[y * ovl_w + x] = col;
        }
    }
}

/* ── Chat state ────────────────────────────────────────────── */

#define CHAT_IDLE  0
#define CHAT_BUSY  1
#define CHAT_DONE  2
#define CHAT_ERR   3

#define MSG_MAX    32
#define MSG_LEN    200
#define INPUT_LEN  512

static volatile long chat_state = CHAT_IDLE;
static char chat_input[INPUT_LEN];
static int  chat_input_len = 0;
static int  chat_visible = 0;
static float ovl_alpha   = 1.0f;     /* overlay fade: 1.0 = full, decays to 0.1 */

typedef struct { char text[MSG_LEN]; int user; int err; } ChatMsg;
static ChatMsg chat_msgs[MSG_MAX];
static int chat_count = 0;

static void chat_add(const char *text, int user, int err) {
    if (chat_count >= MSG_MAX) {
        memmove(chat_msgs, chat_msgs + 1, (MSG_MAX - 1) * sizeof(ChatMsg));
        chat_count--;
    }
    ChatMsg *m = &chat_msgs[chat_count++];
    strncpy(m->text, text, MSG_LEN - 1);
    m->text[MSG_LEN - 1] = 0;
    m->user = user;
    m->err  = err;
}

/* ── LM Studio HTTP client ─────────────────────────────────── */

static char lm_host[128] = "192.168.0.247";
static int  lm_port      = 1234;
static wchar_t lm_host_w[128];
static char lm_model[128] = "";

/* codewave recipe API — chat posts here instead of raw LLM */
static char cw_host[128] = "127.0.0.1";
static int  cw_port      = 7777;
static wchar_t cw_host_w[128];
static HANDLE cw_process  = NULL; /* child process handle */

static int json_escape(const char *in, char *out, int max) {
    int j = 0;
    for (int i = 0; in[i] && j < max - 6; i++) {
        switch (in[i]) {
        case '"':  out[j++]='\\'; out[j++]='"'; break;
        case '\\': out[j++]='\\'; out[j++]='\\'; break;
        case '\n': out[j++]='\\'; out[j++]='n'; break;
        case '\r': out[j++]='\\'; out[j++]='r'; break;
        case '\t': out[j++]='\\'; out[j++]='t'; break;
        default:   out[j++] = in[i]; break;
        }
    }
    out[j] = 0;
    return j;
}

static int json_extract_content(const char *json, char *out, int max) {
    const char *msg = strstr(json, "\"message\"");
    if (!msg) msg = json;
    const char *key = strstr(msg, "\"content\"");
    if (!key) return -1;
    const char *p = key + 9;
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return -1;
    p++;
    int j = 0;
    while (*p && j < max - 1) {
        if (*p == '\\' && *(p+1)) {
            p++;
            switch (*p) {
            case 'n':  out[j++]='\n'; break;
            case 'r':  out[j++]='\r'; break;
            case 't':  out[j++]='\t'; break;
            case '"':  out[j++]='"';  break;
            case '\\': out[j++]='\\'; break;
            case '/':  out[j++]='/';  break;
            default:   out[j++]=*p;   break;
            }
        } else if (*p == '"') {
            break;
        } else {
            out[j++] = *p;
        }
        p++;
    }
    out[j] = 0;
    return j;
}

static void strip_fences(char *s) {
    if (strncmp(s, "```", 3) == 0) {
        char *nl = strchr(s, '\n');
        if (nl) memmove(s, nl + 1, strlen(nl + 1) + 1);
    }
    int len = (int)strlen(s);
    while (len > 0 && (s[len-1]=='\n'||s[len-1]=='\r'||s[len-1]==' ')) s[--len]=0;
    if (len >= 3 && strncmp(s+len-3, "```", 3) == 0) s[len-3] = 0;
}

static void detect_model(void) {
    HINTERNET hS = WinHttpOpen(L"wavehaze/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    if (!hS) return;
    HINTERNET hC = WinHttpConnect(hS, lm_host_w, (INTERNET_PORT)lm_port, 0);
    if (!hC) { WinHttpCloseHandle(hS); return; }
    HINTERNET hR = WinHttpOpenRequest(hC, L"GET", L"/v1/models",
        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hR) { WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); return; }

    WinHttpSetTimeouts(hR, 3000, 3000, 3000, 3000);
    if (!WinHttpSendRequest(hR, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) ||
        !WinHttpReceiveResponse(hR, NULL)) {
        WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        return;
    }

    char buf[8192]; int total = 0;
    DWORD avail, rd;
    while (WinHttpQueryDataAvailable(hR, &avail) && avail > 0) {
        if (total + (int)avail >= (int)sizeof(buf) - 1) break;
        WinHttpReadData(hR, buf + total, avail, &rd);
        total += rd;
    }
    buf[total] = 0;
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);

    /* Find model id — prefer one with "code" in name */
    char *p = buf;
    while ((p = strstr(p, "\"id\"")) != NULL) {
        p += 4;
        while (*p == ' ' || *p == ':' || *p == '"') p++;
        char *start = p;
        while (*p && *p != '"') p++;
        int len = (int)(p - start);
        if (len > 0 && len < 127) {
            char id[128];
            memcpy(id, start, len); id[len] = 0;
            int is_code = (strstr(id,"code") || strstr(id,"Code")) ? 1 : 0;
            if (!lm_model[0] || is_code) {
                strncpy(lm_model, id, sizeof(lm_model) - 1);
                if (is_code) break;
            }
        }
    }
}

/* Validate GLSL has required structure. Returns 1 if valid, 0 if not. */
static int validate_glsl(const char *src) {
    if (!src || !*src) return 0;
    if (!strstr(src, "#version"))    return 0;
    if (!strstr(src, "void main"))   return 0;
    if (!strstr(src, "fragColor"))   return 0;
    /* Must have balanced braces */
    int depth = 0;
    for (const char *p = src; *p; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') depth--;
        if (depth < 0) return 0;
    }
    return depth == 0;
}

/* Try to compile a shader string on the GL thread. Returns 1 if OK. */
static volatile long glsl_test_result = 0;
static const char *glsl_test_src = NULL;

static void glsl_test_compile(void) {
    if (!glsl_test_src) { glsl_test_result = 0; return; }
    GLuint vs = compile_sh(GL_VERTEX_SHADER, vert_src);
    if (!vs) { glsl_test_result = 0; return; }
    GLuint fs = compile_sh(GL_FRAGMENT_SHADER, glsl_test_src);
    glDeleteShader(vs);
    if (!fs) { glsl_test_result = 0; return; }
    glDeleteShader(fs);
    glsl_test_result = 1;
}

static const char *SYSTEM_PROMPT =
    "You are a GLSL fragment shader editor for an audio visualizer. "
    "RULES - follow ALL of these EXACTLY:\\n"
    "1. Output ONLY valid GLSL code. No English text, no markdown, no code fences, no comments about what you changed.\\n"
    "2. First line MUST be: #version 330 core\\n"
    "3. Second line MUST be: out vec4 fragColor;\\n"
    "4. You MUST declare every uniform you use. Available uniforms:\\n"
    "   uniform float iTime;\\n"
    "   uniform float iTimeDelta;\\n"
    "   uniform vec2 iResolution;\\n"
    "   uniform sampler2D iChannel0;  // 512x2 texture: row0=waveform(-1..1), row1=FFT(0..1)\\n"
    "   uniform float iBass;   // 0-1\\n"
    "   uniform float iMid;    // 0-1\\n"
    "   uniform float iHigh;   // 0-1\\n"
    "   uniform float iPeak;   // 0-1\\n"
    "   uniform float iRMS;    // 0-1\\n"
    "5. You MUST have void main() { ... } that writes to fragColor.\\n"
    "6. Use gl_FragCoord.xy for pixel coordinates. iResolution.xy for window size.\\n"
    "7. Sample audio: texture(iChannel0, vec2(x, 0.25)).r for waveform, texture(iChannel0, vec2(x, 0.75)).r for FFT.\\n"
    "8. ALL braces must be balanced. ALL statements must end with semicolons.\\n"
    "9. Do NOT use features above GLSL 330. No compute shaders, no SSBO, no image load/store.\\n"
    "10. Output the COMPLETE shader — not a diff, not a partial snippet.\\n"
    "CRITICAL: Your response must be ONLY the shader code. Start with #version, end with the closing brace of main.";

/* Send a chat request to LM Studio. Returns allocated content or NULL. */
static char *lm_request(const char *shader_src, const char *user_msg, const char *extra_ctx) {
    int esc_sz = (int)strlen(shader_src) * 2 + 1;
    int esc_um = (int)strlen(user_msg) * 2 + 1;
    int esc_ex = extra_ctx ? (int)strlen(extra_ctx) * 2 + 1 : 1;
    char *e_shader = (char *)malloc(esc_sz);
    char *e_msg    = (char *)malloc(esc_um);
    char *e_extra  = (char *)malloc(esc_ex);
    json_escape(shader_src, e_shader, esc_sz);
    json_escape(user_msg,   e_msg,    esc_um);
    if (extra_ctx) json_escape(extra_ctx, e_extra, esc_ex);
    else e_extra[0] = 0;

    int body_max = esc_sz + esc_um + esc_ex + 4096;
    char *body = (char *)malloc(body_max);
    int body_len;
    if (extra_ctx) {
        body_len = snprintf(body, body_max,
            "{\"model\":\"%s\","
            "\"messages\":["
            "{\"role\":\"system\",\"content\":\"%s\"},"
            "{\"role\":\"user\",\"content\":\"Current shader:\\n%s\\n\\nRequest: %s\"},"
            "{\"role\":\"assistant\",\"content\":\"(previous attempt had errors)\"},"
            "{\"role\":\"user\",\"content\":\"Your previous output had this compile error:\\n%s\\n\\n"
            "Fix the error and output the COMPLETE corrected shader. Output ONLY the GLSL code, nothing else.\"}"
            "],\"temperature\":0.3,\"max_tokens\":4096}",
            lm_model, SYSTEM_PROMPT, e_shader, e_msg, e_extra);
    } else {
        body_len = snprintf(body, body_max,
            "{\"model\":\"%s\","
            "\"messages\":["
            "{\"role\":\"system\",\"content\":\"%s\"},"
            "{\"role\":\"user\",\"content\":\"Current shader:\\n%s\\n\\nRequest: %s\"}"
            "],\"temperature\":0.5,\"max_tokens\":4096}",
            lm_model, SYSTEM_PROMPT, e_shader, e_msg);
    }
    free(e_shader); free(e_msg); free(e_extra);

    /* WinHTTP POST */
    HINTERNET hS = WinHttpOpen(L"wavehaze/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    if (!hS) { free(body); return NULL; }
    HINTERNET hC = WinHttpConnect(hS, lm_host_w, (INTERNET_PORT)lm_port, 0);
    if (!hC) { WinHttpCloseHandle(hS); free(body); return NULL; }
    HINTERNET hR = WinHttpOpenRequest(hC, L"POST", L"/v1/chat/completions",
        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hR) { WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); free(body); return NULL; }

    WinHttpAddRequestHeaders(hR, L"Content-Type: application/json\r\n", -1L,
        WINHTTP_ADDREQ_FLAG_ADD);
    WinHttpSetTimeouts(hR, 120000, 120000, 120000, 120000);

    BOOL ok = WinHttpSendRequest(hR, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        body, body_len, body_len, 0);
    free(body);

    if (!ok || !WinHttpReceiveResponse(hR, NULL)) {
        WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        return NULL;
    }

    int resp_max = 256 * 1024;
    char *resp = (char *)malloc(resp_max);
    int total = 0;
    DWORD avail, rd;
    while (WinHttpQueryDataAvailable(hR, &avail) && avail > 0) {
        if (total + (int)avail >= resp_max - 1) break;
        WinHttpReadData(hR, resp + total, avail, &rd);
        total += rd;
    }
    resp[total] = 0;
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);

    char *content = (char *)malloc(resp_max);
    if (json_extract_content(resp, content, resp_max) < 0) {
        fprintf(stderr, "LM parse fail:\n%.500s\n", resp);
        free(resp); free(content);
        return NULL;
    }
    free(resp);
    strip_fences(content);
    return content;
}

/* Request a GL compile test from the main thread and wait for result */
static volatile long glsl_test_request = 0;

static int request_gl_compile_test(const char *src) {
    glsl_test_src = src;
    glsl_test_result = 0;
    InterlockedExchange(&glsl_test_request, 1);
    /* Yield-wait for main thread to run the test (max ~5 sec) */
    for (int i = 0; i < 100; i++) {
        Sleep(50);
        if (InterlockedCompareExchange(&glsl_test_request, 0, 0) == 0)
            return (int)glsl_test_result;
    }
    return 0; /* timeout — assume fail */
}

static DWORD WINAPI chat_thread_fn(LPVOID param) {
    (void)param;
    char user_msg[INPUT_LEN];
    strncpy(user_msg, chat_input, INPUT_LEN - 1);
    user_msg[INPUT_LEN - 1] = 0;

    /* Build JSON body: {"file": "<shader_path>", "instruction": "<user_msg>"} */
    int esc_file = (int)strlen(shader_path) * 2 + 1;
    int esc_msg  = (int)strlen(user_msg) * 2 + 1;
    char *e_file = (char *)malloc(esc_file);
    char *e_msg  = (char *)malloc(esc_msg);
    json_escape(shader_path, e_file, esc_file);
    json_escape(user_msg,    e_msg,  esc_msg);

    int body_max = esc_file + esc_msg + 256;
    char *body = (char *)malloc(body_max);
    int body_len = snprintf(body, body_max,
        "{\"file\":\"%s\",\"instruction\":\"%s\"}",
        e_file, e_msg);
    free(e_file); free(e_msg);

    fprintf(stderr, "codewave POST /recipe → %s:%d\n", cw_host, cw_port);

    /* WinHTTP POST to codewave /recipe */
    HINTERNET hS = WinHttpOpen(L"wavehaze/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    if (!hS) { free(body); chat_add("HTTP open failed", 0, 1);
        InterlockedExchange(&chat_state, CHAT_ERR); return 1; }
    HINTERNET hC = WinHttpConnect(hS, cw_host_w, (INTERNET_PORT)cw_port, 0);
    if (!hC) { WinHttpCloseHandle(hS); free(body);
        chat_add("Cannot connect to codewave", 0, 1);
        InterlockedExchange(&chat_state, CHAT_ERR); return 1; }
    HINTERNET hR = WinHttpOpenRequest(hC, L"POST", L"/recipe",
        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hR) { WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); free(body);
        chat_add("HTTP request failed", 0, 1);
        InterlockedExchange(&chat_state, CHAT_ERR); return 1; }

    WinHttpAddRequestHeaders(hR, L"Content-Type: application/json\r\n", -1L,
        WINHTTP_ADDREQ_FLAG_ADD);
    WinHttpSetTimeouts(hR, 120000, 120000, 120000, 120000);

    BOOL ok = WinHttpSendRequest(hR, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        body, body_len, body_len, 0);
    free(body);

    if (!ok || !WinHttpReceiveResponse(hR, NULL)) {
        WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        chat_add("codewave not responding", 0, 1);
        InterlockedExchange(&chat_state, CHAT_ERR);
        return 1;
    }

    /* Read response */
    int resp_max = 64 * 1024;
    char *resp = (char *)malloc(resp_max);
    int total = 0;
    DWORD avail, rd;
    while (WinHttpQueryDataAvailable(hR, &avail) && avail > 0) {
        if (total + (int)avail >= resp_max - 1) break;
        WinHttpReadData(hR, resp + total, avail, &rd);
        total += rd;
    }
    resp[total] = 0;
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);

    fprintf(stderr, "codewave response (%d bytes): %.200s\n", total, resp);

    /* Check for success in JSON response */
    if (strstr(resp, "\"success\":true") || strstr(resp, "\"success\": true")) {
        chat_add("Shader updated!", 0, 0);
    } else {
        /* Try to extract error message */
        char *err_start = strstr(resp, "\"error\":\"");
        if (!err_start) err_start = strstr(resp, "\"error\": \"");
        if (err_start) {
            char *val = strchr(err_start + 8, '\"');
            if (val) {
                val++;
                char *val_end = strchr(val, '\"');
                if (val_end && val_end - val < 120) {
                    char errbuf[128];
                    int elen = (int)(val_end - val);
                    memcpy(errbuf, val, elen);
                    errbuf[elen] = 0;
                    chat_add(errbuf, 0, 1);
                } else {
                    chat_add("Recipe failed (see codewave log)", 0, 1);
                }
            } else {
                chat_add("Recipe failed", 0, 1);
            }
        } else {
            chat_add("Recipe failed (see codewave log)", 0, 1);
        }
    }

    free(resp);
    InterlockedExchange(&chat_state, CHAT_DONE);
    return 0;
}

/* ── Render chat overlay into pixel buffer ─────────────────── */

static void render_overlay(int win_w) {
    if (win_w > OVL_MAX_W) win_w = OVL_MAX_W;
    ovl_w = win_w;
    memset(ovl_buf, 0, ovl_w * OVL_H * sizeof(uint32_t));

    /* Semi-transparent background */
    ovl_rect(0, 0, ovl_w, OVL_H, RGBA(0, 0, 0, 0xB0));

    /* Input bar at bottom (row 0 = top of overlay in our buffer) */
    int input_y = OVL_H - 14;
    ovl_rect(0, input_y, ovl_w, 14, RGBA(0x18, 0x18, 0x1C, 0xE0));

    char line[600];
    long st = InterlockedCompareExchange(&chat_state, 0, 0);
    if (st == CHAT_BUSY)
        snprintf(line, sizeof(line), "> %s ...", chat_input);
    else
        snprintf(line, sizeof(line), "> %s_", chat_input);
    ovl_text(4, input_y + 3, line, RGBA(0xFF, 0xFF, 0xFF, 0xFF));

    /* Status dot on input bar */
    if (st == CHAT_BUSY)
        ovl_text(ovl_w - 70, input_y + 3, "thinking", RGBA(0xFF, 0xCC, 0x44, 0xFF));

    /* Codewave status line at top-left */
    {
        int cw_alive = 0;
        if (cw_process) {
            DWORD exitCode;
            if (GetExitCodeProcess(cw_process, &exitCode) && exitCode == STILL_ACTIVE)
                cw_alive = 1;
        }
        char status[128];
        if (cw_alive) {
            snprintf(status, sizeof(status), "codewave %s:%d", cw_host, cw_port);
            ovl_rect(4, 3, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
        } else {
            snprintf(status, sizeof(status), "codewave offline");
            ovl_rect(4, 3, 4, 4, RGBA(0xDD, 0x44, 0x44, 0xFF));
        }
        ovl_text(12, 2, status, RGBA(0x88, 0x88, 0x88, 0xFF));

        /* Audio source status */
        char asrc[128];
        if (whip_base) {
            snprintf(asrc, sizeof(asrc), "audio: %s", whip_source[0] ? whip_source : "WHIP");
            ovl_rect(4, 12, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
        } else if (use_builtin_audio && builtin_audio.active) {
            snprintf(asrc, sizeof(asrc), "audio: System Audio (%d Hz)", builtin_audio.sample_rate);
            ovl_rect(4, 12, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
        } else {
            snprintf(asrc, sizeof(asrc), "audio: no source");
            ovl_rect(4, 12, 4, 4, RGBA(0xDD, 0x44, 0x44, 0xFF));
        }
        ovl_text(12, 11, asrc, RGBA(0x88, 0x88, 0x88, 0xFF));

        /* Webcam status */
        if (webcam_enabled) {
            if (webcam.active) {
                char wcam[64];
                snprintf(wcam, sizeof(wcam), "webcam: %dx%d", webcam.width, webcam.height);
                ovl_rect(4, 21, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
                ovl_text(12, 20, wcam, RGBA(0x88, 0x88, 0x88, 0xFF));
            } else {
                ovl_rect(4, 21, 4, 4, RGBA(0xDD, 0x44, 0x44, 0xFF));
                ovl_text(12, 20, "webcam: off", RGBA(0x88, 0x88, 0x88, 0xFF));
            }
        }
    }

    /* Vision status */
    {
        int vis_y = webcam_enabled ? 29 : 20;
        if (vision_active && vision_base) {
            VisionHeader *vh = vision_header(vision_base);
            char vstat[96];
            snprintf(vstat, sizeof(vstat), "vision: %s (hands:%d pose:%d)",
                     vh->source_name, vh->hand_count, vh->pose_detected);
            ovl_rect(4, vis_y, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
            ovl_text(12, vis_y - 1, vstat, RGBA(0x88, 0x88, 0x88, 0xFF));
        } else {
            ovl_rect(4, vis_y, 4, 4, RGBA(0x55, 0x55, 0x55, 0xFF));
            ovl_text(12, vis_y - 1, "vision: not connected", RGBA(0x55, 0x55, 0x55, 0xFF));
        }

        /* Video looper status */
        if (vidloop_enabled) {
            int vl_y = vis_y + 9;
            char vlstat[64];
            if (vid_loop.loop_active) {
                snprintf(vlstat, sizeof(vlstat), "looper: %d frames %dx%d tiles",
                         vid_loop.loop_len, vid_loop.tile_cols, vid_loop.tile_rows);
                ovl_rect(4, vl_y, 4, 4, RGBA(0x44, 0xDD, 0x44, 0xFF));
            } else {
                snprintf(vlstat, sizeof(vlstat), "looper: recording (%d frames)",
                         vid_loop.total_written);
                ovl_rect(4, vl_y, 4, 4, RGBA(0xFF, 0xCC, 0x44, 0xFF));
            }
            ovl_text(12, vl_y - 1, vlstat, RGBA(0x88, 0x88, 0x88, 0xFF));
        }
    }

    /* Available effects list below status */
    {
        static const char *fx_names[] = {
            "spiral", "rings", "particles", "waveform", "waveform_dual",
            "fft_bars", "fft_radial", "center_glow", "tunnel", "plasma",
            "feedback", "kaleidoscope", NULL
        };
        int fx_x = 12;
        int fx_y = 48;  /* below all status lines */
        if (vidloop_enabled) fx_y += 9;
        for (int i = 0; fx_names[i]; i++) {
            int len = (int)strlen(fx_names[i]) * 6 + 8;
            if (fx_x + len > ovl_w - 8) {
                fx_x = 12;
                fx_y += 10;
            }
            ovl_text(fx_x, fx_y, fx_names[i], RGBA(0x66, 0x77, 0x88, 0xFF));
            fx_x += len;
        }
    }

    /* Chat history (drawn above input bar, newest at bottom) */
    int line_h = 10;
    int max_lines = (OVL_H - 20) / line_h;
    int start = chat_count - max_lines;
    if (start < 0) start = 0;
    int y = input_y - 4;
    for (int i = chat_count - 1; i >= start; i--) {
        y -= line_h;
        if (y < 0) break;
        ChatMsg *m = &chat_msgs[i];
        uint32_t col;
        if (m->err)       col = RGBA(0xFF, 0x55, 0x55, 0xFF);
        else if (m->user) col = RGBA(0xCC, 0xCC, 0xCC, 0xFF);
        else              col = RGBA(0x66, 0xCC, 0xFF, 0xFF);
        char prefix[4];
        prefix[0] = m->user ? '>' : ' ';
        prefix[1] = ' '; prefix[2] = 0;
        snprintf(line, sizeof(line), "%s%s", prefix, m->text);
        ovl_text(4, y, line, col);
    }
}

/* ── codewave child process ────────────────────────────────── */

static void cw_start(void) {
    /* Resolve codewave path: exe_dir/../../../../../../codewave/agent.py
       exe is at: .../waveloop/windows/build/tools/wavehaze/Release/wavehaze.exe
       codewave:  .../codewave/agent.py  */
    char exe[512], cw_dir[512], cmdline[1024], python_path[512];
    GetModuleFileNameA(NULL, exe, sizeof(exe));
    fprintf(stderr, "wavehaze exe: %s\n", exe);

    /* Walk up from exe until we find sibling codewave/agent.py */
    strncpy(cw_dir, exe, sizeof(cw_dir) - 1);
    char agent_py[512];
    int found = 0;
    for (int up = 0; up < 12; up++) {
        char *sl = strrchr(cw_dir, '\\');
        if (!sl) break;
        *sl = 0;
        snprintf(agent_py, sizeof(agent_py), "%s\\codewave\\agent.py", cw_dir);
        if (_access(agent_py, 0) == 0) {
            strncat(cw_dir, "\\codewave", sizeof(cw_dir) - strlen(cw_dir) - 1);
            found = 1;
            break;
        }
    }
    if (!found) {
        fprintf(stderr, "codewave not found (searched from %s)\n", exe);
        return;
    }

    /* Find python — try known paths, then fall back to bare "python" */
    python_path[0] = 0;
    const char *candidates[] = {
        "C:\\Python313\\python.exe",
        "C:\\Python312\\python.exe",
        "C:\\Python311\\python.exe",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (_access(candidates[i], 0) == 0) {
            strncpy(python_path, candidates[i], sizeof(python_path) - 1);
            break;
        }
    }
    if (!python_path[0])
        strncpy(python_path, "python", sizeof(python_path) - 1);

    snprintf(cmdline, sizeof(cmdline), "\"%s\" \"%s\" --serve --port %d",
             python_path, agent_py, cw_port);
    fprintf(stderr, "codewave cmd: %s\n", cmdline);
    fprintf(stderr, "codewave dir: %s\n", cw_dir);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    if (CreateProcessA(NULL, cmdline, NULL, NULL, FALSE,
            CREATE_NO_WINDOW, NULL, cw_dir, &si, &pi)) {
        cw_process = pi.hProcess;
        CloseHandle(pi.hThread);
        fprintf(stderr, "codewave started (pid %lu)\n", pi.dwProcessId);

        /* Give it a moment to boot the HTTP server */
        Sleep(3000);
    } else {
        fprintf(stderr, "failed to start codewave (err %lu)\n", GetLastError());
    }
}

static void cw_stop(void) {
    if (cw_process) {
        TerminateProcess(cw_process, 0);
        WaitForSingleObject(cw_process, 3000);
        CloseHandle(cw_process);
        cw_process = NULL;
        fprintf(stderr, "codewave stopped\n");
    }
}

/* ── Render state (globals for render_frame + event watcher) ── */

static SDL_Window  *g_window = NULL;
static Uint64       g_t0     = 0;
static float        g_freq   = 0;
static float        g_last_t = 0;
static int          g_frame  = 0;
static int          g_win_w  = 960, g_win_h = 540;

/* ── Settings menu (Enter key) ─────────────────────────────── */

#define MENU_OFF        0
#define MENU_MAIN       1
#define MENU_AUDIO      2
#define MENU_VIDEO      3
#define MENU_SHADER     4
#define MENU_VISION     5
#define MENU_LOOPER     6

static int  menu_state    = MENU_OFF;
static int  menu_cursor   = 0;

typedef struct { const char *label; int id; } MenuItem;

static const MenuItem main_menu[] = {
    {"Audio Source",     MENU_AUDIO},
    {"Shader Editor",   MENU_SHADER},
    {"Webcam / Video",  MENU_VIDEO},
    {"Vision / ML",     MENU_VISION},
    {"Video Looper",    MENU_LOOPER},
    {NULL, 0}
};

static void render_menu(int win_w) {
    if (menu_state == MENU_OFF) return;

    /* Dark overlay background */
    ovl_rect(0, 0, win_w > OVL_MAX_W ? OVL_MAX_W : win_w, OVL_H, RGBA(0x0A, 0x0A, 0x10, 0xE0));

    const char *title = "SETTINGS";
    switch (menu_state) {
    case MENU_AUDIO:  title = "AUDIO SOURCE"; break;
    case MENU_VIDEO:  title = "WEBCAM / VIDEO"; break;
    case MENU_SHADER: title = "SHADER EDITOR"; break;
    case MENU_VISION: title = "VISION / ML"; break;
    case MENU_LOOPER: title = "VIDEO LOOPER"; break;
    }
    ovl_text(8, 4, title, RGBA(0x66, 0xCC, 0xFF, 0xFF));
    ovl_rect(8, 13, (int)strlen(title) * 6, 1, RGBA(0x33, 0x66, 0x88, 0xFF));

    if (menu_state == MENU_MAIN) {
        for (int i = 0; main_menu[i].label; i++) {
            uint32_t col = (i == menu_cursor)
                ? RGBA(0xFF, 0xFF, 0xFF, 0xFF)
                : RGBA(0x88, 0x88, 0x88, 0xFF);
            char line[128];
            snprintf(line, sizeof(line), "%s %s", (i == menu_cursor) ? ">" : " ", main_menu[i].label);
            ovl_text(12, 20 + i * 12, line, col);
        }
        ovl_text(8, OVL_H - 14, "Up/Down: navigate  Enter: select  Esc: close",
                 RGBA(0x55, 0x55, 0x55, 0xFF));
    } else if (menu_state == MENU_AUDIO) {
        char info[128];
        if (whip_base)
            snprintf(info, sizeof(info), "Source: WHIP (%s)", whip_source);
        else if (use_builtin_audio)
            snprintf(info, sizeof(info), "Source: System Audio (%d Hz)", builtin_audio.sample_rate);
        else
            snprintf(info, sizeof(info), "Source: None");
        ovl_text(12, 22, info, RGBA(0xCC, 0xCC, 0xCC, 0xFF));

        char bands[128];
        snprintf(bands, sizeof(bands), "Bass: %.2f  Mid: %.2f  High: %.2f  Peak: %.2f",
                 au_bass, au_mid, au_high, au_peak);
        ovl_text(12, 36, bands, RGBA(0x88, 0x88, 0x88, 0xFF));
        ovl_text(8, OVL_H - 14, "Esc: back", RGBA(0x55, 0x55, 0x55, 0xFF));
    } else if (menu_state == MENU_VIDEO) {
        char info[128];
        if (webcam_enabled && webcam.active)
            snprintf(info, sizeof(info), "Webcam: %dx%d (iChannel2)", webcam.width, webcam.height);
        else if (webcam_enabled)
            snprintf(info, sizeof(info), "Webcam: enabled but inactive");
        else
            snprintf(info, sizeof(info), "Webcam: disabled (use -w flag)");
        ovl_text(12, 22, info, RGBA(0xCC, 0xCC, 0xCC, 0xFF));
        ovl_text(8, OVL_H - 14, "Esc: back", RGBA(0x55, 0x55, 0x55, 0xFF));
    } else if (menu_state == MENU_SHADER) {
        char info[128];
        snprintf(info, sizeof(info), "Shader: %s", shader_path);
        ovl_text(12, 22, info, RGBA(0xCC, 0xCC, 0xCC, 0xFF));
        char cw_info[128];
        int cw_alive = 0;
        if (cw_process) {
            DWORD ec; if (GetExitCodeProcess(cw_process, &ec) && ec == STILL_ACTIVE) cw_alive = 1;
        }
        snprintf(cw_info, sizeof(cw_info), "Codewave: %s (%s:%d)",
                 cw_alive ? "running" : "offline", cw_host, cw_port);
        ovl_text(12, 36, cw_info, RGBA(0x88, 0x88, 0x88, 0xFF));
        char lm_info[128];
        snprintf(lm_info, sizeof(lm_info), "LM Studio: %s @ %s:%d",
                 lm_model[0] ? lm_model : "not detected", lm_host, lm_port);
        ovl_text(12, 50, lm_info, RGBA(0x88, 0x88, 0x88, 0xFF));
        ovl_text(8, OVL_H - 14, "Esc: back", RGBA(0x55, 0x55, 0x55, 0xFF));
    } else if (menu_state == MENU_VISION) {
        if (vision_active && vision_base) {
            VisionHeader *vh = vision_header(vision_base);
            char info[128];
            snprintf(info, sizeof(info), "Source: %s  Hands: %d  Pose: %s",
                     vh->source_name, vh->hand_count,
                     vh->pose_detected ? "yes" : "no");
            ovl_text(12, 22, info, RGBA(0xCC, 0xCC, 0xCC, 0xFF));
            char gestures[128];
            const char *gnames[] = {"none","open","fist","pinch","point","peace"};
            snprintf(gestures, sizeof(gestures), "Gesture L: %s  R: %s  Spread L: %.1f R: %.1f",
                     gnames[vh->gesture_left < 6 ? vh->gesture_left : 0],
                     gnames[vh->gesture_right < 6 ? vh->gesture_right : 0],
                     vh->hand_spread_l, vh->hand_spread_r);
            ovl_text(12, 36, gestures, RGBA(0x88, 0x88, 0x88, 0xFF));
        } else {
            ovl_text(12, 22, "Vision: not connected", RGBA(0x88, 0x88, 0x88, 0xFF));
            ovl_text(12, 36, "Run: python connectors/vision-mediapipe/vision_connector.py",
                     RGBA(0x55, 0x55, 0x55, 0xFF));
        }
        ovl_text(8, OVL_H - 14, "Esc: back", RGBA(0x55, 0x55, 0x55, 0xFF));
    } else if (menu_state == MENU_LOOPER) {
        char info[128];
        if (!vidloop_enabled)
            snprintf(info, sizeof(info), "Looper: disabled (use --loop flag)");
        else if (vid_loop.loop_active)
            snprintf(info, sizeof(info), "Looper: %d frames, %dx%d tiles, phase: %.2f",
                     vid_loop.loop_len, vid_loop.tile_cols, vid_loop.tile_rows,
                     vid_loop.internal_phase);
        else
            snprintf(info, sizeof(info), "Looper: recording (%d frames buffered)",
                     vid_loop.total_written);
        ovl_text(12, 22, info, RGBA(0xCC, 0xCC, 0xCC, 0xFF));
        ovl_text(8, OVL_H - 14, "Esc: back", RGBA(0x55, 0x55, 0x55, 0xFF));
    }
}

/* ── render_frame — called from main loop AND event watcher ── */

static void render_frame(void)
{
    /* Handle GL compile test request from chat thread */
    if (InterlockedCompareExchange(&glsl_test_request, 0, 0) == 1) {
        glsl_test_compile();
        InterlockedExchange(&glsl_test_request, 0);
    }

    /* Chat state machine */
    long cs = InterlockedCompareExchange(&chat_state, 0, 0);
    if (cs == CHAT_DONE || cs == CHAT_ERR) {
        chat_input[0] = 0;
        chat_input_len = 0;
        ovl_alpha = 1.0f;
        InterlockedExchange(&chat_state, CHAT_IDLE);
    }

    /* Retry WHIP connection */
    if (!whip_base && !use_builtin_audio && g_frame % 90 == 0)
        shm_open();
    if (!whip_base && g_frame % 300 == 0) {
        if (shm_open() == 0 && use_builtin_audio) {
            fprintf(stderr, "WHIP connector detected, switching from system audio\n");
            audio_capture_stop(&builtin_audio);
            use_builtin_audio = 0;
        }
    }

    /* Poll audio */
    if (whip_base) {
        if (shm_poll())
            process_audio(shm_buf, shm_frames);
    } else if (use_builtin_audio) {
        static float cap_buf[AC_RING_FRAMES * 2];
        int n = audio_capture_read(&builtin_audio, cap_buf, 1024);
        if (n > 0)
            process_audio(cap_buf, n);
    }

    /* Hot reload */
    if (g_frame % 30 == 0)
        check_reload();

    /* Timing */
    float now = (float)(SDL_GetPerformanceCounter() - g_t0) / g_freq;
    float dt  = now - g_last_t;
    g_last_t = now;

    /* Fade overlay toward 0.1 alpha when idle */
    if (chat_visible) {
        ovl_alpha += (0.1f - ovl_alpha) * dt * 0.4f;
        if (ovl_alpha < 0.1f) ovl_alpha = 0.1f;
    }

    /* ── Render ──────────────────────────────────── */

    /* Upload audio texture */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, audio_tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FFT_N, 2,
                    GL_RED, GL_FLOAT, tex_data);

    /* Bind previous frame as iChannel1 */
    int fb_prev = 1 - fb_cur;
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, fb_tex[fb_prev]);

    /* Upload webcam as iChannel2 */
    if (webcam_enabled && webcam.active) {
        if (webcam_poll(&webcam)) {
            glActiveTexture(GL_TEXTURE0 + 2);
            glBindTexture(GL_TEXTURE_2D, cam_tex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                            webcam.width, webcam.height,
                            GL_RGBA, GL_UNSIGNED_BYTE, webcam.pixels);
        } else {
            glActiveTexture(GL_TEXTURE0 + 2);
            glBindTexture(GL_TEXTURE_2D, cam_tex);
        }
    }

    /* Feed webcam frames to video looper */
    if (vidloop_enabled && webcam_enabled && webcam.active && webcam.pixels) {
        vidloop_push_frame(&vid_loop, webcam.pixels, webcam.width, webcam.height);

        float bp = 0, bpm_val = 120.0f;
        if (whip_has_bands && whip_base) {
            WhipBands *b = whip_bands(whip_base);
            bp = b->beat_phase;
            bpm_val = b->bpm > 0 ? b->bpm : 120.0f;
        }

        uint8_t *loop_frame = NULL;
        if (vid_loop.loop_active && vid_loop.tile_cols * vid_loop.tile_rows > 1)
            loop_frame = vidloop_composite(&vid_loop, bp, bpm_val, dt);
        else
            loop_frame = vidloop_get_frame(&vid_loop, bp, bpm_val, dt);

        if (loop_frame) {
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, vidloop_tex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                            vid_loop.frame_w, vid_loop.frame_h,
                            GL_RGBA, GL_UNSIGNED_BYTE, loop_frame);
        }
    }

    /* Poll vision connector and upload mask */
    if (!vision_active && g_frame % 300 == 0)
        vis_open();

    if (vision_active && vis_poll()) {
        VisionHeader *vh = vision_header(vision_base);
        if (vh->features & VISION_HAS_MASK) {
            glActiveTexture(GL_TEXTURE4);
            glBindTexture(GL_TEXTURE_2D, mask_tex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                            VISION_MASK_W, VISION_MASK_H,
                            GL_RED, GL_UNSIGNED_BYTE, vision_mask(vision_base));
        }
    }

    /* Render viz into current FBO */
    glBindFramebuffer(GL_FRAMEBUFFER, fb_fbo[fb_cur]);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (viz_prog) {
        glUseProgram(viz_prog);
        glUniform1f(glGetUniformLocation(viz_prog, "iTime"), now);
        glUniform1f(glGetUniformLocation(viz_prog, "iTimeDelta"), dt);
        glUniform2f(glGetUniformLocation(viz_prog, "iResolution"),
                    (float)g_win_w, (float)g_win_h);
        glUniform1i(glGetUniformLocation(viz_prog, "iChannel0"), 0);
        glUniform1i(glGetUniformLocation(viz_prog, "iChannel1"), 1);
        glUniform1i(glGetUniformLocation(viz_prog, "iChannel2"), 2);
        glUniform1f(glGetUniformLocation(viz_prog, "iBass"), au_bass);
        glUniform1f(glGetUniformLocation(viz_prog, "iMid"),  au_mid);
        glUniform1f(glGetUniformLocation(viz_prog, "iHigh"), au_high);
        glUniform1f(glGetUniformLocation(viz_prog, "iPeak"), au_peak);
        glUniform1f(glGetUniformLocation(viz_prog, "iRMS"),  au_rms);

        /* Extended uniforms (Tier 1+ WHIP) */
        if (whip_has_bands && whip_base) {
            WhipBands *b = whip_bands(whip_base);
            glUniform1f(glGetUniformLocation(viz_prog, "iSub"), b->sub);
            glUniform1f(glGetUniformLocation(viz_prog, "iBrightness"), b->brightness);
            glUniform1f(glGetUniformLocation(viz_prog, "iOnset"), b->onset);
            glUniform1f(glGetUniformLocation(viz_prog, "iEnergyDelta"), b->energy_delta);
            glUniform1f(glGetUniformLocation(viz_prog, "iBPM"), b->bpm);
            glUniform1f(glGetUniformLocation(viz_prog, "iBeatPhase"), b->beat_phase);
        }

        /* Transport uniforms (Tier 2 WHIP) */
        if (whip_base && whip_header(whip_base)->tier >= 2) {
            WhipTransport *tr = whip_transport(whip_base);
            glUniform1f(glGetUniformLocation(viz_prog, "iPlaying"), (float)tr->playing);
            glUniform1f(glGetUniformLocation(viz_prog, "iSpeed"), tr->speed);
        }

        /* Video looper texture (iChannel3) */
        glUniform1i(glGetUniformLocation(viz_prog, "iChannel3"), 3);

        /* Vision mask texture (iChannel4) */
        glUniform1i(glGetUniformLocation(viz_prog, "iChannel4"), 4);

        /* Vision uniforms */
        if (vision_active && vision_base) {
            VisionHeader *vh = vision_header(vision_base);
            glUniform1f(glGetUniformLocation(viz_prog, "iHandCount"), (float)vh->hand_count);
            glUniform1f(glGetUniformLocation(viz_prog, "iPoseDetected"), (float)vh->pose_detected);
            glUniform1f(glGetUniformLocation(viz_prog, "iHandSpreadL"), vh->hand_spread_l);
            glUniform1f(glGetUniformLocation(viz_prog, "iHandSpreadR"), vh->hand_spread_r);
            glUniform1f(glGetUniformLocation(viz_prog, "iGestureL"), (float)vh->gesture_left);
            glUniform1f(glGetUniformLocation(viz_prog, "iGestureR"), (float)vh->gesture_right);
            glUniform1f(glGetUniformLocation(viz_prog, "iBodyCenterX"), vh->body_center_x);
            glUniform1f(glGetUniformLocation(viz_prog, "iBodyCenterY"), vh->body_center_y);
            glUniform1f(glGetUniformLocation(viz_prog, "iBodyHeight"), vh->body_height);

            if (vh->hand_count > 0 && (vh->features & VISION_HAS_HANDS)) {
                VisionPoint3 *lh = vision_hand_left(vision_base);
                VisionPoint3 *rh = vision_hand_right(vision_base);
                glUniform2f(glGetUniformLocation(viz_prog, "iHandPosL"),
                            lh[8].x, lh[8].y);
                glUniform2f(glGetUniformLocation(viz_prog, "iHandPosR"),
                            rh[8].x, rh[8].y);
            }
        }

        /* Video loop state */
        glUniform1f(glGetUniformLocation(viz_prog, "iLoopActive"),
                    (float)(vidloop_enabled && vid_loop.loop_active));
        glUniform1f(glGetUniformLocation(viz_prog, "iLoopPhase"),
                    vid_loop.internal_phase);

        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    /* Blit current FBO to screen */
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb_fbo[fb_cur]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fb_w, fb_h, 0, 0, g_win_w, g_win_h,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    /* Swap ping-pong */
    fb_cur = fb_prev;

    /* Draw overlay (chat or settings menu) */
    if ((chat_visible || menu_state != MENU_OFF) && ovl_prog) {
        if (menu_state != MENU_OFF) {
            ovl_w = g_win_w > OVL_MAX_W ? OVL_MAX_W : g_win_w;
            memset(ovl_buf, 0, ovl_w * OVL_H * sizeof(uint32_t));
            render_menu(g_win_w);
        } else {
            render_overlay(g_win_w);
        }
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ovl_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ovl_w, OVL_H,
                        GL_RGBA, GL_UNSIGNED_BYTE, ovl_buf);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(ovl_prog);
        glUniform1i(glGetUniformLocation(ovl_prog, "uTex"), 0);
        glUniform2f(glGetUniformLocation(ovl_prog, "uRes"),
                    (float)g_win_w, (float)g_win_h);
        glUniform1f(glGetUniformLocation(ovl_prog, "uOvlH"), (float)OVL_H);
        glUniform1f(glGetUniformLocation(ovl_prog, "uAlpha"),
                    menu_state != MENU_OFF ? 1.0f : ovl_alpha);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
    }

    SDL_GL_SwapWindow(g_window);
    g_frame++;
}

/* ── Event watcher — renders during window drag/resize ─────── */

static int SDLCALL event_watcher(void *data, SDL_Event *event)
{
    (void)data;
    if (event->type == SDL_WINDOWEVENT) {
        if (event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            g_win_w = event->window.data1;
            g_win_h = event->window.data2;
            glViewport(0, 0, g_win_w, g_win_h);
            glBindTexture(GL_TEXTURE_2D, ovl_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_win_w, OVL_H, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            fb_setup(g_win_w, g_win_h);
        }
        if (event->window.event == SDL_WINDOWEVENT_EXPOSED ||
            event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            render_frame();
        }
    }
    return 0;
}

/* ── Main ──────────────────────────────────────────────────── */

int main(int argc, char *argv[])
{
    /* Lower process priority so we never starve audio source */
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);

    /* Parse args */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc)
            strncpy(shader_path, argv[++i], sizeof(shader_path) - 1);
        else if (strcmp(argv[i], "-H") == 0 && i + 1 < argc)
            strncpy(lm_host, argv[++i], sizeof(lm_host) - 1);
        else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc)
            lm_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-ch") == 0 && i + 1 < argc)
            strncpy(cw_host, argv[++i], sizeof(cw_host) - 1);
        else if (strcmp(argv[i], "-cp") == 0 && i + 1 < argc)
            cw_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--webcam") == 0)
            webcam_enabled = 1;
        else if (strcmp(argv[i], "--loop") == 0)
            vidloop_enabled = 1;
        else {
            fprintf(stderr, "wavehaze — GLSL audio visualizer\n"
                "  -s PATH    Shader file (default: default.glsl)\n"
                "  -H HOST    LM Studio host (default: %s)\n"
                "  -P PORT    LM Studio port (default: %d)\n"
                "  -ch HOST   codewave host (default: %s)\n"
                "  -cp PORT   codewave port (default: %d)\n"
                "  -w         Enable webcam input (iChannel2)\n"
                "  --loop     Enable video looper (iChannel3)\n"
                "  Tab        Toggle chat overlay\n", lm_host, lm_port, cw_host, cw_port);
            return 0;
        }
    }

    /* Resolve shader path relative to exe */
    if (shader_path[0] != '/' && shader_path[0] != '\\' &&
        !(shader_path[0] && shader_path[1] == ':')) {
        char exe[512];
        GetModuleFileNameA(NULL, exe, sizeof(exe));
        char *sl = strrchr(exe, '\\');
        if (sl) { *(sl + 1) = 0; }
        char tmp[512];
        snprintf(tmp, sizeof(tmp), "%s%s", exe, shader_path);
        strncpy(shader_path, tmp, sizeof(shader_path) - 1);
    }

    /* Convert hosts to wide string for WinHTTP */
    MultiByteToWideChar(CP_UTF8, 0, lm_host, -1, lm_host_w, 128);
    MultiByteToWideChar(CP_UTF8, 0, cw_host, -1, cw_host_w, 128);

    /* Init SDL */
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

    int win_w = 960, win_h = 540;
    SDL_Window *window = SDL_CreateWindow("wavehaze",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
    if (!window) {
        fprintf(stderr, "Window: %s\n", SDL_GetError());
        SDL_Quit(); return 1;
    }
    SDL_GLContext glctx = SDL_GL_CreateContext(window);
    if (!glctx) {
        fprintf(stderr, "GL context: %s\n", SDL_GetError());
        SDL_DestroyWindow(window); SDL_Quit(); return 1;
    }
    SDL_GL_SetSwapInterval(1);

    /* Load GL functions */
    if (gl_load_all() < 0) {
        SDL_GL_DeleteContext(glctx); SDL_DestroyWindow(window);
        SDL_Quit(); return 1;
    }
    fprintf(stderr, "GL: %s\n", (const char *)glGetString(GL_VERSION));

    /* VAO + VBO: fullscreen triangle */
    float tri[] = { -1,-1, 3,-1, -1,3 };
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);

    /* Audio texture: 512x2, R32F */
    glGenTextures(1, &audio_tex);
    glBindTexture(GL_TEXTURE_2D, audio_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, FFT_N, 2, 0, GL_RED, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /* Webcam texture (iChannel2) */
    glGenTextures(1, &cam_tex);
    glBindTexture(GL_TEXTURE_2D, cam_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 480, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /* Video looper texture (iChannel3) */
    glGenTextures(1, &vidloop_tex);
    glBindTexture(GL_TEXTURE_2D, vidloop_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 480, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /* Vision segmentation mask texture (iChannel4) */
    glGenTextures(1, &mask_tex);
    glBindTexture(GL_TEXTURE_2D, mask_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, VISION_MASK_W, VISION_MASK_H, 0,
                 GL_RED, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /* Ping-pong FBOs for feedback */
    fb_setup(win_w, win_h);

    /* Overlay texture */
    glGenTextures(1, &ovl_tex);
    glBindTexture(GL_TEXTURE_2D, ovl_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, win_w, OVL_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    /* Compile overlay shader program */
    {
        GLuint vs = compile_sh(GL_VERTEX_SHADER, vert_src);
        GLuint fs = compile_sh(GL_FRAGMENT_SHADER, ovl_frag_src);
        if (vs && fs) ovl_prog = link_prog(vs, fs);
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
    }

    /* Load viz shader */
    if (load_viz() < 0)
        fprintf(stderr, "Initial shader load failed\n");

    /* Open WHIP shared memory, fall back to built-in system audio */
    if (shm_open() < 0) {
        fprintf(stderr, "No WHIP connector found, starting system audio capture...\n");
        if (audio_capture_start(&builtin_audio) == 0) {
            use_builtin_audio = 1;
            strncpy(whip_source, "System Audio", sizeof(whip_source) - 1);
        } else {
            fprintf(stderr, "System audio capture failed (no audio input)\n");
        }
    }

    /* Open webcam if enabled */
    if (webcam_enabled) {
        if (webcam_open(&webcam, 0, 640, 480) == 0) {
            /* Resize cam_tex to actual webcam dimensions */
            glBindTexture(GL_TEXTURE_2D, cam_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, webcam.width, webcam.height, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            fprintf(stderr, "Webcam: %dx%d → iChannel2\n", webcam.width, webcam.height);
        } else {
            fprintf(stderr, "Webcam: failed to open (iChannel2 disabled)\n");
            webcam_enabled = 0;
        }
    }

    /* Init video looper (uses webcam frames) */
    if (vidloop_enabled && webcam_enabled) {
        int vw = webcam.active ? webcam.width : 640;
        int vh = webcam.active ? webcam.height : 480;
        if (vidloop_init(&vid_loop, vw, vh, VIDLOOP_MAX_FRAMES) == 0) {
            vidloop_set_tiles(&vid_loop, 2, 2);  /* default 2x2 grid */
            fprintf(stderr, "Video looper: %dx%d, %d frame buffer\n", vw, vh, VIDLOOP_MAX_FRAMES);
        } else {
            fprintf(stderr, "Video looper: init failed\n");
            vidloop_enabled = 0;
        }
    }

    /* Try to connect vision shared memory */
    if (vis_open() == 0) {
        fprintf(stderr, "Vision: connected\n");
    } else {
        fprintf(stderr, "Vision: not available (will retry)\n");
    }

    /* Detect LM Studio model */
    detect_model();
    if (lm_model[0])
        fprintf(stderr, "LM Studio: %s @ %s:%d\n", lm_model, lm_host, lm_port);
    else
        fprintf(stderr, "LM Studio not reachable (chat will retry)\n");

    /* Start codewave recipe server as child process */
    cw_start();
    fprintf(stderr, "codewave: %s:%d\n", cw_host, cw_port);

    fprintf(stderr, "\n== wavehaze running ==\n  Shader: %s\n  Tab = chat  Enter = settings\n\n", shader_path);

    /* Init render state globals */
    g_window = window;
    g_t0     = SDL_GetPerformanceCounter();
    g_freq   = (float)SDL_GetPerformanceFrequency();
    g_last_t = 0;
    g_frame  = 0;
    g_win_w  = win_w;
    g_win_h  = win_h;

    /* Register event watcher so rendering continues during window drag/resize */
    SDL_AddEventWatch(event_watcher, NULL);

    int running = 1;

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT:
                running = 0;
                break;

            case SDL_WINDOWEVENT:
                /* Size changes handled by event_watcher for live resize */
                if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    g_win_w = ev.window.data1;
                    g_win_h = ev.window.data2;
                }
                break;

            case SDL_KEYDOWN:
                /* Settings menu takes priority */
                if (menu_state != MENU_OFF) {
                    if (ev.key.keysym.sym == SDLK_ESCAPE) {
                        if (menu_state == MENU_MAIN)
                            menu_state = MENU_OFF;
                        else {
                            menu_state = MENU_MAIN;
                            menu_cursor = 0;
                        }
                    } else if (menu_state == MENU_MAIN) {
                        if (ev.key.keysym.sym == SDLK_UP) {
                            menu_cursor--;
                            int count = 0;
                            while (main_menu[count].label) count++;
                            if (menu_cursor < 0) menu_cursor = count - 1;
                        } else if (ev.key.keysym.sym == SDLK_DOWN) {
                            menu_cursor++;
                            int count = 0;
                            while (main_menu[count].label) count++;
                            if (menu_cursor >= count) menu_cursor = 0;
                        } else if (ev.key.keysym.sym == SDLK_RETURN) {
                            menu_state = main_menu[menu_cursor].id;
                        }
                    }
                    break;
                }

                if (ev.key.keysym.sym == SDLK_r && !chat_visible) {
                    /* R = randomize shader input values */
                    au_bass = (float)(rand() % 1000) / 1000.0f;
                    au_mid  = (float)(rand() % 1000) / 1000.0f;
                    au_high = (float)(rand() % 1000) / 1000.0f;
                    au_peak = (float)(rand() % 1000) / 1000.0f;
                    au_rms  = 0.2f + (float)(rand() % 600) / 1000.0f;
                    /* Randomize FFT bins for visual variety */
                    for (int i = 0; i < FFT_N / 2; i++)
                        fft_smooth[i] = (float)(rand() % 1000) / 1000.0f;
                    /* Repack texture data */
                    for (int i = 0; i < FFT_N; i++) {
                        tex_data[i]         = ((float)(rand() % 2000) - 1000.0f) / 1000.0f;
                        tex_data[FFT_N + i] = (i < FFT_N / 2) ? fft_smooth[i] : 0;
                    }
                } else if (ev.key.keysym.sym == SDLK_TAB) {
                    chat_visible = !chat_visible;
                    if (chat_visible) { SDL_StartTextInput(); ovl_alpha = 1.0f; }
                    else SDL_StopTextInput();
                } else if (ev.key.keysym.sym == SDLK_RETURN && !chat_visible) {
                    /* Enter opens settings menu when chat is closed */
                    menu_state = MENU_MAIN;
                    menu_cursor = 0;
                } else if (chat_visible) {
                    if (ev.key.keysym.sym == SDLK_RETURN) {
                        ovl_alpha = 1.0f;
                        if (chat_input_len > 0 &&
                            InterlockedCompareExchange(&chat_state, 0, 0) == CHAT_IDLE) {
                            if (!lm_model[0]) detect_model();
                            if (!lm_model[0]) {
                                chat_add("LM Studio offline", 0, 1);
                            } else {
                                chat_add(chat_input, 1, 0);
                                InterlockedExchange(&chat_state, CHAT_BUSY);
                                HANDLE ht = CreateThread(NULL, 0, chat_thread_fn, NULL, 0, NULL);
                                if (ht) {
                                    SetThreadPriority(ht, THREAD_PRIORITY_IDLE);
                                    CloseHandle(ht);
                                }
                            }
                        }
                    } else if (ev.key.keysym.sym == SDLK_BACKSPACE) {
                        ovl_alpha = 1.0f;
                        if (chat_input_len > 0)
                            chat_input[--chat_input_len] = 0;
                    } else if (ev.key.keysym.sym == SDLK_ESCAPE) {
                        chat_visible = 0;
                        SDL_StopTextInput();
                    }
                }
                break;

            case SDL_TEXTINPUT:
                if (chat_visible && menu_state == MENU_OFF) {
                    ovl_alpha = 1.0f;
                    int len = (int)strlen(ev.text.text);
                    if (chat_input_len + len < INPUT_LEN - 1) {
                        memcpy(chat_input + chat_input_len, ev.text.text, len);
                        chat_input_len += len;
                        chat_input[chat_input_len] = 0;
                    }
                }
                break;
            }
        }

        render_frame();
    }

    /* Cleanup */
    if (use_builtin_audio) audio_capture_stop(&builtin_audio);
    if (webcam_enabled && webcam.active) webcam_close(&webcam);
    if (vidloop_enabled) vidloop_destroy(&vid_loop);
    vis_close();
    shm_close();
    if (viz_prog) glDeleteProgram(viz_prog);
    if (ovl_prog) glDeleteProgram(ovl_prog);
    if (audio_tex) glDeleteTextures(1, &audio_tex);
    if (cam_tex)       glDeleteTextures(1, &cam_tex);
    if (vidloop_tex)   glDeleteTextures(1, &vidloop_tex);
    if (mask_tex)      glDeleteTextures(1, &mask_tex);
    if (ovl_tex)   glDeleteTextures(1, &ovl_tex);
    if (fb_fbo[0]) glDeleteFramebuffers(2, fb_fbo);
    if (fb_tex[0]) glDeleteTextures(2, fb_tex);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
    SDL_GL_DeleteContext(glctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    cw_stop();
    return 0;
}
