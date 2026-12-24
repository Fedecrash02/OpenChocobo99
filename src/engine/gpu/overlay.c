#include "overlay.h"
#include "frame_pacer.h"
#include "gpu.h"
#include <GL/glcorearb.h>
#include <stdio.h>
#include <string.h>

#define GL_FUNCTIONS(X) \
    X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) X(PFNGLBLENDFUNCPROC, BlendFunc) \
    X(PFNGLCLEARPROC, Clear) X(PFNGLCLEARCOLORPROC, ClearColor) X(PFNGLCOMPILESHADERPROC, CompileShader) \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLDISABLEPROC, Disable) \
    X(PFNGLDRAWARRAYSPROC, DrawArrays) X(PFNGLENABLEPROC, Enable) X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
    X(PFNGLSCISSORPROC, Scissor) X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLUNIFORM4FPROC, Uniform4f) \
    X(PFNGLUSEPROGRAMPROC, UseProgram) X(PFNGLVIEWPORTPROC, Viewport)

static struct {
#define X(type, name) type name;
    GL_FUNCTIONS(X)
#undef X
} gl;

static bool load_functions(void) {
    static int loaded = -1;
    if (loaded >= 0) return loaded;
    loaded = 1;
#define X(type, name) gl.name = (type)gpu_gl_proc("gl" #name); if (!gl.name) loaded = 0;
    GL_FUNCTIONS(X)
#undef X
    return loaded;
}

// ------------------------------------------------------------------ scanlines

static ScanlineLevel g_scanlines = SCANLINES_OFF;
void overlay_set_scanlines(ScanlineLevel level) { g_scanlines = level; }

static const char* const VS =
    "#version 330 core\n"
    "void main() { gl_Position = vec4(float(gl_VertexID & 1) * 2.0 - 1.0, float(gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0); }\n";
// Drawn with twice the product of the two colours: 0.5 leaves the picture as it is. The
// beam is bright in the middle of each of the 240 lines and the phosphors come in
// stripes, one per pixel of the window; the gain gives back most of the light.
static const char* const FS =
    "#version 330 core\n"
    "uniform vec4 u_area;\n"                            // left, top (from below), lines per pixel, strength
    "out vec4 o_color;\n"
    "void main() {\n"
    "    vec2 at = gl_FragCoord.xy - u_area.xy;\n"
    "    float dark = u_area.w * (0.5 + 0.5 * cos(6.2831853 * at.y * u_area.z));\n"
    "    float stripe = mod(floor(at.x), 3.0);\n"
    "    vec3 mask = 1.0 - 0.35 * u_area.w * vec3(stripe != 0.0, stripe != 1.0, stripe != 2.0);\n"
    "    o_color = vec4(0.5 * (1.0 + 0.55 * u_area.w) * (1.0 - dark) * mask, 1.0);\n"
    "}\n";

static GLuint build(void) {
    const GLuint p = gl.CreateProgram();
    const char* const source[2] = { VS, FS };
    for (int i = 0; i < 2; i++) {
        const GLuint s = gl.CreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        gl.ShaderSource(s, 1, &source[i], NULL);
        gl.CompileShader(s);
        gl.AttachShader(p, s);
    }
    gl.LinkProgram(p);
    GLint ok = 0;
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) printf("[OVERLAY] scanlines need OpenGL 3.3\n");
    return ok ? p : 0;
}

static void draw_scanlines(int x, int bottom, int w, int h) {
    static GLuint program = 0, vao = 0;
    static GLint area;
    static bool tried = false;
    if (!tried) {
        tried = true;
        program = build();
        if (program) { gl.GenVertexArrays(1, &vao); area = gl.GetUniformLocation(program, "u_area"); }
    }
    // Less than 2 pixels per line: only stripes and moire would show
    if (!program || h < 480) return;
    gl.Viewport(x, bottom, w, h);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
    gl.UseProgram(program);
    gl.Uniform4f(area, (float)x, (float)(bottom + h), 240.0f / (float)h, g_scanlines == SCANLINES_LIGHT ? 0.3f : 0.65f);
    gl.BindVertexArray(vao);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.BindVertexArray(0);
    gl.Disable(GL_BLEND);
}

// ------------------------------------------------------------------- counter

static bool g_counter = false;
void overlay_set_counter(bool on) { g_counter = on; }

// 3x5 pixels, a row per octal digit, from the top
static unsigned glyph(char c) {
    static const char CHARS[] = "0123456789.FPSM";
    static const unsigned BITS[] = { 075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,
                                     000002, 074744, 075744, 074717, 057755 };
    const char* p = c ? strchr(CHARS, c) : NULL;
    return p ? BITS[p - CHARS] : 0u;
}

static void fill(int x, int y, int w, int h, int window_h, float shade) {
    gl.Scissor(x, window_h - y - h, w, h);
    gl.ClearColor(shade, shade, shade, 1.0f);
    gl.Clear(GL_COLOR_BUFFER_BIT);
}

/* In the corner that the HUD of the races leaves empty: bottom right. */
static void draw_counter(int right, int bottom, int h, int window_h) {
    double fps, work;
    char text[32];
    frame_pacer_rate(&fps, &work);
    const int n = snprintf(text, sizeof(text), "%.0f FPS  %.1f MS", fps, work), size = h >= 480 ? h / 360 + 1 : 1;
    const int x = right - (n * 4 + 2) * size, y = bottom - 8 * size;
    gl.Enable(GL_SCISSOR_TEST);
    fill(x - size, y - size, (n * 4 + 1) * size, 7 * size, window_h, 0.0f);
    for (int i = 0; i < n; i++)
        for (int bit = 0; bit < 15; bit++)
            if (glyph(text[i]) >> (14 - bit) & 1u) fill(x + (i * 4 + bit % 3) * size, y + bit / 3 * size, size, size, window_h, 0.9f);
    gl.Disable(GL_SCISSOR_TEST);
}

void overlay_draw(int x, int y, int w, int h, int window_h) {
    if ((g_scanlines == SCANLINES_OFF && !g_counter) || !load_functions()) return;
    if (g_scanlines != SCANLINES_OFF) draw_scanlines(x, window_h - y - h, w, h);
    if (g_counter) draw_counter(x + w, y + h, h, window_h);
}
