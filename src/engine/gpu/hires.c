#include "hires.h"
#include "gpu.h"
#include "frame_pacer.h"
#include <GL/glcorearb.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VRAM_W 1024
#define VRAM_H 512                                      // rows with frame buffers
#define VRAM_ROWS 1024
#define SURFACE_W (320 + 2 * HIRES_MARGIN)
#define MAX_VERTICES (3 * 8192)
#define BUFFER_VERTICES (4 * MAX_VERTICES)              // several batches go through it before it is replaced

// ------------------------------------------------------------------- OpenGL

#define GL_FUNCTIONS(X) \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture) X(PFNGLATTACHSHADERPROC, AttachShader) \
    X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBINDFRAGDATALOCATIONINDEXEDPROC, BindFragDataLocationIndexed) \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) X(PFNGLBINDTEXTUREPROC, BindTexture) \
    X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) X(PFNGLBLENDEQUATIONPROC, BlendEquation) \
    X(PFNGLBLENDFUNCPROC, BlendFunc) X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) \
    X(PFNGLBUFFERDATAPROC, BufferData) X(PFNGLBUFFERSUBDATAPROC, BufferSubData) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) X(PFNGLCLEARPROC, Clear) \
    X(PFNGLCLEARCOLORPROC, ClearColor) X(PFNGLCOMPILESHADERPROC, CompileShader) \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLCREATESHADERPROC, CreateShader) \
    X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) X(PFNGLDELETESHADERPROC, DeleteShader) \
    X(PFNGLDELETETEXTURESPROC, DeleteTextures) X(PFNGLDISABLEPROC, Disable) X(PFNGLDRAWARRAYSPROC, DrawArrays) \
    X(PFNGLENABLEPROC, Enable) X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) X(PFNGLFINISHPROC, Finish) \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) X(PFNGLGENBUFFERSPROC, GenBuffers) \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLGENTEXTURESPROC, GenTextures) \
    X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLGETERRORPROC, GetError) X(PFNGLGETINTEGERVPROC, GetIntegerv) \
    X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) X(PFNGLGETPROGRAMIVPROC, GetProgramiv) \
    X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) X(PFNGLGETSHADERIVPROC, GetShaderiv) \
    X(PFNGLGETSTRINGPROC, GetString) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
    X(PFNGLLINKPROGRAMPROC, LinkProgram) X(PFNGLMAPBUFFERRANGEPROC, MapBufferRange) X(PFNGLPIXELSTOREIPROC, PixelStorei) X(PFNGLSCISSORPROC, Scissor) \
    X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLTEXIMAGE2DPROC, TexImage2D) X(PFNGLTEXPARAMETERIPROC, TexParameteri) \
    X(PFNGLTEXSUBIMAGE2DPROC, TexSubImage2D) X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUNIFORM2FPROC, Uniform2f) \
    X(PFNGLUNIFORM4FPROC, Uniform4f) X(PFNGLUNMAPBUFFERPROC, UnmapBuffer) X(PFNGLUSEPROGRAMPROC, UseProgram) \
    X(PFNGLVERTEXATTRIBIPOINTERPROC, VertexAttribIPointer) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
    X(PFNGLVIEWPORTPROC, Viewport)

static struct {
#define X(type, name) type name;
    GL_FUNCTIONS(X)
#undef X
} gl;

static bool load_functions(void) {
    bool ok = true;
#define X(type, name) gl.name = (type)gpu_gl_proc("gl" #name); if (!gl.name) { ok = false; printf("[HIRES] gl" #name " is missing\n"); }
    GL_FUNCTIONS(X)
#undef X
    return ok;
}

// ------------------------------------------------------------------- shaders

static const char* const DRAW_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"               // x, y, depth
    "layout(location=1) in vec2 a_uv;\n"
    "layout(location=2) in vec4 a_color;\n"
    "layout(location=3) in uvec4 a_paint;\n"            // page | bpp, clut, window, flags
    "layout(location=4) in ivec4 a_bounds;\n"
    "uniform vec4 u_view;\n"                            // left, top, 2 / width, 2 / height
    "smooth out vec2 v_uv; noperspective out vec3 v_color;\n"
    "flat out uvec4 v_paint; flat out ivec4 v_bounds;\n"
    "void main() {\n"
    "    float w = a_pos.z > 0.0 ? a_pos.z : 1.0;\n"
    "    gl_Position = vec4(((a_pos.xy - u_view.xy) * u_view.zw - 1.0) * w, 0.0, w);\n"
    "    v_uv = a_uv; v_color = a_color.rgb * 255.0; v_paint = a_paint; v_bounds = a_bounds;\n"
    "}\n";

// Colours are 0-255 until the end. o_factor multiplies what is already there.
static const char* const DRAW_FS =
    "#version 330 core\n"
    "smooth in vec2 v_uv; noperspective in vec3 v_color;\n"
    "flat in uvec4 v_paint; flat in ivec4 v_bounds;\n"
    "uniform usampler2D u_vram;\n"
    "uniform vec4 u_view; uniform vec2 u_scale;\n"      // surface pixels per PS1 pixel
    "uniform int u_anisotropy, u_bilinear, u_dither, u_pass;\n"     // pass 1: opaque pixels only, 2: the others only
    "out vec4 o_color; out vec4 o_factor;\n"
    "const int DITHER[16] = int[16](-4,0,-3,1, 2,-2,3,-1, -3,1,-4,0, 3,-1,2,-2);\n"
    "uint vram(uint x, uint y) { return texelFetch(u_vram, ivec2(x & 1023u, y & 1023u), 0).r; }\n"
    "uint texel(vec2 at) {\n"
    "    ivec2 i = clamp(ivec2(floor(at)), v_bounds.xy, v_bounds.zw) & 255;\n"
    "    uint win = v_paint.z;\n"
    "    uvec2 mask = uvec2(win & 31u, (win >> 5) & 31u) << 3, off = uvec2((win >> 10) & 31u, (win >> 15) & 31u) << 3;\n"
    "    uvec2 t = (uvec2(i) & ~mask) | (off & mask);\n"
    "    uint px = v_paint.x & 1023u, py = (v_paint.x >> 10) & 1023u, bpp = v_paint.x >> 20;\n"
    "    uint cx = v_paint.y & 1023u, cy = v_paint.y >> 10;\n"
    "    if (bpp == 0u) return vram(cx + ((vram(px + (t.x >> 2), py + t.y) >> ((t.x & 3u) * 4u)) & 15u), cy);\n"
    "    if (bpp == 1u) return vram(cx + ((vram(px + (t.x >> 1), py + t.y) >> ((t.x & 1u) * 8u)) & 255u), cy);\n"
    "    return vram(px + t.x, py + t.y);\n"
    "}\n"
    "vec3 rgb5(uint t) { return vec3(t & 31u, (t >> 5) & 31u, (t >> 10) & 31u); }\n"
         // Adds a texel, unless it is transparent: colour, opaque share, share with the semi-transparency bit
    "void add(vec2 at, float share, bool copy, inout vec3 sum, inout float seen, inout float stp) {\n"
    "    uint t = texel(at);\n"
    "    if (t == 0u && !copy) return;\n"
    "    sum += rgb5(t) * share; seen += share; stp += float(t >> 15) * share;\n"
    "}\n"
    "void main() {\n"
    "    uint flags = v_paint.w;\n"
    "    bool textured = (flags & 1u) != 0u, raw = (flags & 2u) != 0u, semi = (flags & 4u) != 0u;\n"
    "    bool dither = (flags & 8u) != 0u, copy = (flags & 16u) != 0u, sharp = copy || (flags & 128u) != 0u;\n"
    "    uint blend = (flags >> 5) & 3u;\n"
    "    vec3 c = v_color; float covered = 1.0;\n"
    "    if (textured) {\n"
         // The console samples at the corner of a pixel and rounds to the nearest texel
    "        vec2 dx = dFdx(v_uv), dy = dFdy(v_uv);\n"
    "        vec2 at = v_uv - 0.5 * (dx * u_scale.x + dy * u_scale.y) + 0.502;\n"
    "        vec2 major = dot(dx, dx) > dot(dy, dy) ? dx : dy, minor = major == dx ? dy : dx;\n"
    "        int n = u_anisotropy < 2 || sharp ? 1 : int(clamp(ceil(length(major) / max(length(minor), 1.0)), 1.0, float(u_anisotropy)));\n"
    "        vec3 sum = vec3(0.0); float seen = 0.0, stp = 0.0;\n"
    "        for (int i = 0; i < n; i++) {\n"
    "            vec2 p = at + major * ((float(i) + 0.5) / float(n) - 0.5);\n"
    "            if (u_bilinear == 0 || sharp) { add(p, 1.0, copy, sum, seen, stp); continue; }\n"
    "            p -= 0.5;\n"
    "            vec2 f = fract(p);\n"
    "            add(p, (1.0 - f.x) * (1.0 - f.y), false, sum, seen, stp); add(p + vec2(1, 0), f.x * (1.0 - f.y), false, sum, seen, stp);\n"
    "            add(p + vec2(0, 1), (1.0 - f.x) * f.y, false, sum, seen, stp); add(p + vec2(1, 1), f.x * f.y, false, sum, seen, stp);\n"
    "        }\n"
         // A sprite far away is smaller than its image: every pixel is the average of the texels under
         // it, borders included. Larger than its image, it keeps its pixels sharp
    "        if (sharp && !copy && !semi && (dot(dx, dx) > 1.1 || dot(dy, dy) > 1.1)) {\n"
    "            ivec2 k = clamp(ivec2(ceil(vec2(length(dx), length(dy)) * 2.0)), ivec2(1), ivec2(8));\n"
    "            sum = vec3(0.0); seen = 0.0;\n"
    "            for (int j = 0; j < k.y; j++) for (int i = 0; i < k.x; i++)\n"
    "                add(v_uv + 0.5 + dx * ((float(i) + 0.5) / float(k.x) - 0.5) + dy * ((float(j) + 0.5) / float(k.y) - 0.5), 1.0, false, sum, seen, stp);\n"
    "            covered = seen / float(k.x * k.y); n = 1; seen = max(seen, 0.0001); if (covered < 0.02) discard;\n"
    "        }\n"
    "        else if (seen * 2.0 < float(n) || seen == 0.0) discard;\n"
    "        semi = semi && stp * 2.0 >= seen;\n"
    "        c = sum / seen;\n"
    "        c = raw || copy ? c * (255.0 / 31.0) : u_dither != 0 ? floor(c * v_color / 16.0) : c * v_color * (255.0 / (31.0 * 128.0));\n"
    "    }\n"
    "    if (u_pass == 1 && semi || u_pass == 2 && !semi) discard;\n"
    "    if (u_dither != 0 && !copy && !(textured && raw)) {\n"
    "        ivec2 p = ivec2(floor(gl_FragCoord.xy / u_scale + u_view.xy)) & 3;\n"
    "        c = floor(clamp(floor(c + 0.01) + (dither ? float(DITHER[p.y * 4 + p.x]) : 0.0), 0.0, 255.0) / 8.0) * (255.0 / 31.0);\n"
    "    }\n"
    "    c = clamp(c / 255.0, 0.0, 1.0);\n"
    "    if (semi && blend == 0u) c *= 0.5;\n"
    "    if (semi && blend == 3u) c *= 0.25;\n"
         // Alpha tells FXAA what it may touch; what is semi-transparent leaves it as it was
    "    o_color = vec4(c * covered, semi || sharp ? 0.0 : 1.0);\n"
    "    o_factor = vec4(vec3(!semi ? 1.0 - covered : blend == 0u ? 0.5 : 1.0), semi ? 1.0 : 0.0);\n"
    "}\n";

static const char* const SCREEN_VS =
    "#version 330 core\n"
    "uniform vec4 u_source;\n"                          // left, top, width, height in 0-1
    "uniform vec4 u_size; out vec2 v_at;\n"
    "void main() {\n"
    "    vec2 p = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
    "    v_at = u_source.xy + p * u_source.zw;\n"
    "    gl_Position = vec4(p.x * 2.0 - 1.0, (p.y * 2.0 - 1.0) * u_size.z, 0.0, 1.0);\n"
    "}\n";
static const char* const COPY_FS =
    "#version 330 core\n"
    "uniform sampler2D u_image; in vec2 v_at; out vec4 o_color;\n"
    "void main() { o_color = vec4(texture(u_image, v_at).rgb, 1.0); }\n";
// FXAA: blends along the edges, found from the contrast of the four corners. Texts and
// panels (alpha 0) are left alone, and so is what touches them.
static const char* const FXAA_FS =
    "#version 330 core\n"
    "uniform sampler2D u_image; uniform vec4 u_size, u_limit; in vec2 v_at; out vec4 o_color;\n"
    "vec3 px(vec2 at) { return texture(u_image, clamp(at, u_limit.xy, u_limit.zw)).rgb; }\n"
    "float alpha(vec2 d) { return texture(u_image, clamp(v_at + d * u_size.xy, u_limit.xy, u_limit.zw)).a; }\n"
    "float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "void main() {\n"
    "    vec2 t = u_size.xy;\n"
    "    vec3 m = px(v_at);\n"
    "    vec4 near = vec4(alpha(vec2(-1, -1)), alpha(vec2(1, -1)), alpha(vec2(-1, 1)), alpha(vec2(1, 1)));\n"
    "    if (alpha(vec2(0)) + dot(near, vec4(1.0)) < 4.5) { o_color = vec4(m, 1.0); return; }\n"
    "    float nw = luma(px(v_at + t * vec2(-1, -1))), ne = luma(px(v_at + t * vec2(1, -1)));\n"
    "    float sw = luma(px(v_at + t * vec2(-1, 1))), se = luma(px(v_at + t)), mid = luma(m);\n"
    "    float lo = min(mid, min(min(nw, ne), min(sw, se))), hi = max(mid, max(max(nw, ne), max(sw, se)));\n"
    "    if (hi - lo < max(0.0312, hi * 0.125)) { o_color = vec4(m, 1.0); return; }\n"
    "    vec2 dir = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));\n"
    "    float reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);\n"
    "    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), -8.0, 8.0) * t;\n"
    "    vec3 a = 0.5 * (px(v_at + dir * (1.0 / 3.0 - 0.5)) + px(v_at + dir * (2.0 / 3.0 - 0.5)));\n"
    "    vec3 b = a * 0.5 + 0.25 * (px(v_at - dir * 0.5) + px(v_at + dir * 0.5));\n"
    "    float l = luma(b);\n"
    "    o_color = vec4(l < lo || l > hi ? a : b, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char* source) {
    const GLuint s = gl.CreateShader(type);
    GLint ok = 0;
    gl.ShaderSource(s, 1, &source, NULL);
    gl.CompileShader(s);
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (ok) return s;
    char log[1024];
    gl.GetShaderInfoLog(s, sizeof(log), NULL, log);
    printf("[HIRES] shader: %s\n", log);
    return 0;
}

static GLuint link(const char* vs, const char* fs) {
    const GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs), p = gl.CreateProgram();
    if (!v || !f) return 0;
    gl.AttachShader(p, v);
    gl.AttachShader(p, f);
    gl.BindFragDataLocationIndexed(p, 0, 0, "o_color");
    if (fs == DRAW_FS) gl.BindFragDataLocationIndexed(p, 0, 1, "o_factor");
    gl.LinkProgram(p);
    gl.DeleteShader(v);
    gl.DeleteShader(f);
    GLint ok = 0;
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok) return p;
    char log[1024];
    gl.GetProgramInfoLog(p, sizeof(log), NULL, log);
    printf("[HIRES] program: %s\n", log);
    return 0;
}

// --------------------------------------------------------------------- state

typedef struct {
    float    x, y, depth, u, v;
    uint8_t  r, g, b, a;
    uint32_t paint[4];
    int16_t  bounds[4];
} Vertex;

typedef struct { GLuint texture, framebuffer; int w, h; } Image;
typedef struct { int x1, y1, x2, y2; } Rect;            // x2, y2 excluded

static struct {
    bool        started, usable, on;
    HiresConfig config;
    GLuint      draw, copy, fxaa;                       // programs
    GLint       u_view, u_scale, u_anisotropy, u_bilinear, u_dither, u_pass;
    GLint       copy_source, copy_size, fxaa_source, fxaa_size, fxaa_limit;
    GLuint      vao, empty_vao, vbo, vram_texture;

    Image       image[HIRES_SURFACES], filtered;
    int32_t     top[HIRES_SURFACES];
    float       scale;                                  // of the surfaces that exist
    int         max_size;

    const uint16_t* vram;
    Rect        dirty;                                  // of the copy of VRAM

    int         target;
    Rect        clip;
    Vertex      vertex[MAX_VERTICES];
    int         vertices;
    int         buffer_used;                            // vertices of the buffer that the driver may still read
    bool        subtract;                               // the batch has blending mode 2
} s;

static int surface_rows(int surface) { return surface == HIRES_MAIN ? VRAM_H : 256; }

// Row of a surface, in pixels, where row y of VRAM is. The game draws one image at row 0
// and the next at 240 or, in the story, at 256: whatever the scale, each starts at a
// whole pixel, or the picture would shake while they alternate.
static float to_pixel(int surface, int first, int y) {
    const float k = (float)s.image[surface].h / (float)surface_rows(surface);
    const int frame = first >= 256 && surface == HIRES_MAIN && first < 360 ? 256 : first >= 240 ? 240 : 0;
    return roundf((float)(frame - s.top[surface]) * k) + (float)(y - frame) * k;
}

static void set_filter(GLint filter) {
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static Image create_image(int w, int h) {
    Image i = { 0, 0, w, h };
    gl.GenTextures(1, &i.texture);
    gl.BindTexture(GL_TEXTURE_2D, i.texture);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    set_filter(GL_NEAREST);
    gl.GenFramebuffers(1, &i.framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, i.framebuffer);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, i.texture, 0);
    gl.Disable(GL_SCISSOR_TEST);
    gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    return i;
}

static void delete_image(Image* i) {
    if (i->texture) gl.DeleteTextures(1, &i->texture);
    if (i->framebuffer) gl.DeleteFramebuffers(1, &i->framebuffer);
    memset(i, 0, sizeof(*i));
}

// What gpu.c expects to find: it sets the rest at every image.
static void restore_state(void) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.Disable(GL_SCISSOR_TEST);
    gl.Disable(GL_BLEND);
    gl.BlendEquation(GL_FUNC_ADD);
    gl.BindVertexArray(0);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

static bool start(void) {
    if (s.started) return s.usable;
    s.started = true;
    GLint major = 0, minor = 0, dual = 0;
    if (!load_functions()) return false;
    gl.GetIntegerv(GL_MAJOR_VERSION, &major);
    gl.GetIntegerv(GL_MINOR_VERSION, &minor);
    gl.GetIntegerv(GL_MAX_DUAL_SOURCE_DRAW_BUFFERS, &dual);
    gl.GetIntegerv(GL_MAX_TEXTURE_SIZE, &s.max_size);
    printf("[HIRES] %s, OpenGL %d.%d, textures up to %d\n", (const char*)gl.GetString(GL_RENDERER), major, minor, s.max_size);
    if (major * 10 + minor < 33 || dual < 1 || s.max_size < 4096) { printf("[HIRES] OpenGL 3.3 is required\n"); return false; }

    s.draw = link(DRAW_VS, DRAW_FS);
    s.copy = link(SCREEN_VS, COPY_FS);
    s.fxaa = link(SCREEN_VS, FXAA_FS);
    if (!s.draw || !s.copy || !s.fxaa) return false;
    s.u_view = gl.GetUniformLocation(s.draw, "u_view");
    s.u_scale = gl.GetUniformLocation(s.draw, "u_scale");
    s.u_anisotropy = gl.GetUniformLocation(s.draw, "u_anisotropy");
    s.u_bilinear = gl.GetUniformLocation(s.draw, "u_bilinear");
    s.u_dither = gl.GetUniformLocation(s.draw, "u_dither");
    s.u_pass = gl.GetUniformLocation(s.draw, "u_pass");
    s.copy_source = gl.GetUniformLocation(s.copy, "u_source");
    s.copy_size = gl.GetUniformLocation(s.copy, "u_size");
    s.fxaa_source = gl.GetUniformLocation(s.fxaa, "u_source");
    s.fxaa_size = gl.GetUniformLocation(s.fxaa, "u_size");
    s.fxaa_limit = gl.GetUniformLocation(s.fxaa, "u_limit");

    gl.GenVertexArrays(1, &s.empty_vao);
    gl.GenVertexArrays(1, &s.vao);
    gl.GenBuffers(1, &s.vbo);
    gl.BindVertexArray(s.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s.vbo);
    s.buffer_used = BUFFER_VERTICES;
    for (GLuint i = 0; i < 5; i++) gl.EnableVertexAttribArray(i);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void*)offsetof(Vertex, x));
    gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void*)offsetof(Vertex, u));
    gl.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (const void*)offsetof(Vertex, r));
    gl.VertexAttribIPointer(3, 4, GL_UNSIGNED_INT, sizeof(Vertex), (const void*)offsetof(Vertex, paint));
    gl.VertexAttribIPointer(4, 4, GL_SHORT, sizeof(Vertex), (const void*)offsetof(Vertex, bounds));

    gl.GenTextures(1, &s.vram_texture);
    gl.BindTexture(GL_TEXTURE_2D, s.vram_texture);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, VRAM_W, VRAM_ROWS, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, NULL);
    set_filter(GL_NEAREST);
    s.usable = true;
    return true;
}

// Surfaces of the size that the options and the window ask for. What they show is
// kept, so that nothing flickers.
static void update_size(void) {
    float scale = s.config.scale;
    if (scale <= 0.0f) {
        int x, y, w, h;
        gpu_present_area(4.0 / 3.0, 0, 0, &x, &y, &w, &h);  // never less than what is needed
        scale = h > 240 ? (float)h / 240.0f : 1.0f;
    }
    const float most = floorf((float)s.max_size / VRAM_H);
    if (scale > most) scale = most;
    if (scale == s.scale) return;
    frame_pacer_driver(true);
    for (int i = 0; i < HIRES_SURFACES; i++) {
        const Image old = s.image[i];
        const Image now = create_image((int)lroundf(SURFACE_W * scale), (int)lroundf((float)surface_rows(i) * scale));
        if (old.texture) {
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, old.framebuffer);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, now.framebuffer);
            gl.BlitFramebuffer(0, 0, old.w, old.h, 0, 0, now.w, now.h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            Image gone = old;
            delete_image(&gone);
        }
        s.image[i] = now;
    }
    delete_image(&s.filtered);
    s.scale = scale;
    printf("[HIRES] %.2fx: %dx%d\n", scale, s.image[0].w, (int)lroundf(240.0f * scale));
    if (gl.GetError() != GL_NO_ERROR) printf("[HIRES] the driver reported an error while creating the surfaces\n");
    restore_state();
    frame_pacer_driver(false);
}

// Drivers finish to compile a program when it draws for the first time, which can take
// most of a second: better now than during a race.
static void warm_up(void) {
    static bool done = false;
    if (done) return;
    done = true;
    const GLuint programs[3] = { s.draw, s.copy, s.fxaa };
    gl.BindFramebuffer(GL_FRAMEBUFFER, s.image[HIRES_EXTRA0].framebuffer);
    gl.Viewport(0, 0, 1, 1);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_SRC1_COLOR);
    gl.BindVertexArray(s.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s.vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(BUFFER_VERTICES * sizeof(Vertex)), NULL, GL_STREAM_DRAW);
    for (int i = 0; i < 3; i++) {
        if (i) { gl.Disable(GL_BLEND); gl.BindVertexArray(s.empty_vao); }
        gl.UseProgram(programs[i]);
        gl.BindTexture(GL_TEXTURE_2D, i ? s.image[HIRES_EXTRA1].texture : s.vram_texture);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
    }
    gl.Finish();
    restore_state();
}

bool hires_enable(const HiresConfig* config) {
    if (!start()) return false;
    s.config = *config;
    update_size();
    warm_up();
    if (!s.on) {
        s.dirty = (Rect){ 0, 0, VRAM_W, VRAM_ROWS };
        s.vertices = 0;
        s.on = true;
    }
    return true;
}

void hires_disable(void) {
    if (!s.on) return;
    s.on = false;
    for (int i = 0; i < HIRES_SURFACES; i++) delete_image(&s.image[i]);
    delete_image(&s.filtered);
    s.scale = 0.0f;
    restore_state();
}

bool hires_enabled(void) { return s.on; }

// ------------------------------------------------------------------- drawing

static bool is_empty(Rect r) { return r.x1 >= r.x2 || r.y1 >= r.y2; }

static void set_scissor(Rect r) {
    const int x1 = (int)lroundf((float)(r.x1 + HIRES_MARGIN) * s.scale), x2 = (int)lroundf((float)(r.x2 + HIRES_MARGIN) * s.scale);
    const int y1 = (int)lroundf(to_pixel(s.target, r.y1, r.y1)), y2 = (int)lroundf(to_pixel(s.target, r.y1, r.y2));
    gl.Enable(GL_SCISSOR_TEST);
    gl.Scissor(x1, y1, x2 > x1 ? x2 - x1 : 0, y2 > y1 ? y2 - y1 : 0);
}

static void draw_batch(void) {
    if (!s.vertices) return;
    frame_pacer_driver(true);
    const Image* i = &s.image[s.target];
    gl.BindFramebuffer(GL_FRAMEBUFFER, i->framebuffer);
    gl.Viewport(0, 0, i->w, i->h);
    set_scissor(s.clip);
    gl.UseProgram(s.draw);
    const float top = -to_pixel(s.target, s.clip.y1, 0) * (float)surface_rows(s.target) / (float)i->h;     // the row at pixel 0
    gl.Uniform4f(s.u_view, -HIRES_MARGIN, top, 2.0f / SURFACE_W, 2.0f / (float)surface_rows(s.target));
    gl.Uniform2f(s.u_scale, (float)i->w / SURFACE_W, (float)i->h / (float)surface_rows(s.target));
    gl.Uniform1i(s.u_anisotropy, s.config.anisotropy);
    gl.Uniform1i(s.u_bilinear, s.config.bilinear);
    gl.Uniform1i(s.u_dither, s.config.dither);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s.vram_texture);
    gl.BindVertexArray(s.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s.vbo);
    if (s.buffer_used + s.vertices > BUFFER_VERTICES) {         // a new one: nobody has to wait for the old
        gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(BUFFER_VERTICES * sizeof(Vertex)), NULL, GL_STREAM_DRAW);
        s.buffer_used = 0;
    }
    const int first = s.buffer_used;
    // This part of the buffer has never been used: without a promise some drivers would wait
    // for the batches before, or copy all of it
    const GLintptr offset = (GLintptr)((size_t)first * sizeof(Vertex));
    const GLsizeiptr size = (GLsizeiptr)((size_t)s.vertices * sizeof(Vertex));
    void* to = gl.MapBufferRange(GL_ARRAY_BUFFER, offset, size, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (to) memcpy(to, s.vertex, (size_t)size);
    if (!to || !gl.UnmapBuffer(GL_ARRAY_BUFFER)) gl.BufferSubData(GL_ARRAY_BUFFER, offset, size, s.vertex);
    s.buffer_used += s.vertices;
    gl.Enable(GL_BLEND);
    gl.BlendEquation(GL_FUNC_ADD);
    gl.BlendFunc(GL_ONE, GL_SRC1_COLOR);
    gl.Uniform1i(s.u_pass, s.subtract ? 1 : 0);
    gl.DrawArrays(GL_TRIANGLES, first, s.vertices);
    if (s.subtract) {
        gl.BlendEquation(GL_FUNC_REVERSE_SUBTRACT);
        gl.Uniform1i(s.u_pass, 2);
        gl.DrawArrays(GL_TRIANGLES, first, s.vertices);
    }
    s.vertices = 0;
    frame_pacer_driver(false);
}

static void upload_vram(void) {
    if (is_empty(s.dirty) || !s.vram) return;
    frame_pacer_driver(true);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s.vram_texture);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 2);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, VRAM_W);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, s.dirty.x1, s.dirty.y1, s.dirty.x2 - s.dirty.x1, s.dirty.y2 - s.dirty.y1,
                     GL_RED_INTEGER, GL_UNSIGNED_SHORT, s.vram + s.dirty.y1 * VRAM_W + s.dirty.x1);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    s.dirty = (Rect){ 0 };
    frame_pacer_driver(false);
}

void hires_vram_changed(const uint16_t* vram, int32_t x, int32_t y, int32_t w, int32_t h) {
    s.vram = vram;
    if (!s.on || w <= 0 || h <= 0) return;
    draw_batch();                                       // it uses the pixels of before
    if (x + w > VRAM_W) { x = 0; w = VRAM_W; }          // wraps around
    if (y + h > (y < VRAM_H ? VRAM_H : VRAM_ROWS)) { y = 0; h = VRAM_ROWS; }
    const Rect r = { x, y, x + w, y + h };
    if (is_empty(s.dirty)) { s.dirty = r; return; }
    const Rect u = { r.x1 < s.dirty.x1 ? r.x1 : s.dirty.x1, r.y1 < s.dirty.y1 ? r.y1 : s.dirty.y1,
                     r.x2 > s.dirty.x2 ? r.x2 : s.dirty.x2, r.y2 > s.dirty.y2 ? r.y2 : s.dirty.y2 };
    const int apart = (r.x2 - r.x1) * (r.y2 - r.y1) + (s.dirty.x2 - s.dirty.x1) * (s.dirty.y2 - s.dirty.y1);
    if ((u.x2 - u.x1) * (u.y2 - u.y1) > 4 * apart) upload_vram();       // far from each other: one at a time
    else s.dirty = u;
    if (is_empty(s.dirty)) s.dirty = r;
}

void hires_target(int surface, int32_t top) {
    if (!s.on) return;
    if (surface == s.target && s.top[surface] == top) return;
    draw_batch();
    s.target = surface;
    s.top[surface] = top;
}

void hires_clip(int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    const Rect r = { x1, y1, x2 + 1, y2 + 1 };
    if (!s.on || !memcmp(&r, &s.clip, sizeof(r))) return;
    draw_batch();
    s.clip = r;
}

void hires_triangle(const HiresPaint* p, const HiresVertex v[3]) {
    if (!s.on || is_empty(s.clip)) return;
    // Subtraction needs a blending equation of its own; with textures, whose opaque
    // pixels replace what is below, each primitive must be complete before the next.
    const bool subtract = p->semi && p->blend == 2;
    if (subtract != s.subtract || (subtract && p->textured) || s.vertices + 3 > MAX_VERTICES) draw_batch();
    s.subtract = subtract;
    if (p->textured) upload_vram();
    const uint32_t flags = (uint32_t)p->textured | (uint32_t)p->raw << 1 | (uint32_t)p->semi << 2 | (uint32_t)p->dither << 3 |
                           (uint32_t)p->copy << 4 | p->blend << 5 | (uint32_t)p->flat << 7;
    const bool perspective = v[0].depth > 0.0f && v[1].depth > 0.0f && v[2].depth > 0.0f;
    for (int i = 0; i < 3; i++) {
        s.vertex[s.vertices++] = (Vertex){
            v[i].x, v[i].y, perspective ? v[i].depth : 0.0f, v[i].u, v[i].v, v[i].r, v[i].g, v[i].b, 255,
            { p->page_x | p->page_y << 10 | p->bpp << 20, p->clut_x | p->clut_y << 10, p->window, flags },
            { (int16_t)p->u1, (int16_t)p->v1, (int16_t)p->u2, (int16_t)p->v2 }
        };
    }
}

void hires_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (!s.on) return;
    draw_batch();
    frame_pacer_driver(true);
    gl.BindFramebuffer(GL_FRAMEBUFFER, s.image[s.target].framebuffer);
    set_scissor((Rect){ x, y, x + w, y + h });
    gl.ClearColor((float)(rgb & 0xFF) / 255.0f, (float)((rgb >> 8) & 0xFF) / 255.0f, (float)((rgb >> 16) & 0xFF) / 255.0f, 1.0f);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    frame_pacer_driver(false);
}

// -------------------------------------------------------------- presentation

void hires_release(void) {
    if (!s.on) return;
    draw_batch();
    restore_state();
}

void hires_present(int surface, int32_t x, int32_t y, int32_t w, int32_t h, double aspect, double fps) {
    if (!s.on) return;
    draw_batch();
    frame_pacer_driver(true);
    const Image* i = &s.image[surface];
    // Whole pixels of the surface: a fraction would soften the picture, or show a row too many
    const float kx = (float)i->w / SURFACE_W, ky = (float)i->h / (float)surface_rows(surface);
    const float left = roundf((float)(x + HIRES_MARGIN) * kx) / (float)i->w, top = to_pixel(surface, y, y) / (float)i->h;
    const float width = roundf((float)w * kx) / (float)i->w, height = roundf((float)h * ky) / (float)i->h;
    int vx, vy, vw, vh;
    const bool whole = gpu_present_area(aspect, (uint32_t)w, s.scale == 1.0f ? (uint32_t)h : 0u, &vx, &vy, &vw, &vh);
    const bool shrink = (float)vh < (float)h * s.scale - 0.5f;

    gl.Disable(GL_BLEND);
    gl.Disable(GL_SCISSOR_TEST);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindVertexArray(s.empty_vao);
    if (s.config.fxaa) {
        // Same size and position as the surface, so that what follows does not change
        if (s.filtered.w != i->w || s.filtered.h != i->h) {
            delete_image(&s.filtered);
            s.filtered = create_image(i->w, i->h);
        }
        gl.BindFramebuffer(GL_FRAMEBUFFER, s.filtered.framebuffer);
        gl.Viewport((GLint)lroundf(left * i->w), (GLint)lroundf(top * i->h), (GLsizei)lroundf(width * i->w), (GLsizei)lroundf(height * i->h));
        gl.UseProgram(s.fxaa);
        gl.Uniform4f(s.fxaa_source, left, top, width, height);
        gl.Uniform4f(s.fxaa_size, 1.0f / i->w, 1.0f / i->h, 1.0f, 0.0f);
        gl.Uniform4f(s.fxaa_limit, left + 0.5f / i->w, top + 0.5f / i->h, left + width - 0.5f / i->w, top + height - 0.5f / i->h);
        gl.BindTexture(GL_TEXTURE_2D, i->texture);
        set_filter(GL_LINEAR);
        gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        i = &s.filtered;
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gpu_clear(0, 0, 0);
    gl.Viewport(vx, vy, vw, vh);
    gl.UseProgram(s.copy);
    gl.Uniform4f(s.copy_source, left, top, width, height);
    gl.Uniform4f(s.copy_size, 0.0f, 0.0f, -1.0f, 0.0f);         // the first row is at the top of the window
    gl.BindTexture(GL_TEXTURE_2D, i->texture);
    set_filter((s.config.smooth && !whole) || shrink ? GL_LINEAR : GL_NEAREST);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    restore_state();
    frame_pacer_driver(false);
    gpu_present_end(fps);
    update_size();                                      // the window may have changed
}
