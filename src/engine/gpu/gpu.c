#include "gpu.h"
#include "frame_pacer.h"
#include "hires.h"
#include "overlay.h"
#include "../core/core.h"
#include "../core/platform.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <windows.h>

/* Define base GL types manually to avoid conflicting GL headers */
#ifndef APIENTRY
#define APIENTRY __stdcall
#endif
typedef void             GLvoid;

/* Track batch flush logging to reduce log spam */
static u32 gpu_flush_call_counter = 0;
static bool gpu_flush_logged_first = false;
typedef unsigned char    GLboolean;
typedef unsigned int     GLbitfield;
typedef signed char      GLbyte;
typedef short            GLshort;
typedef int              GLint;
typedef int              GLsizei;
typedef unsigned char    GLubyte;
typedef unsigned short   GLushort;
typedef unsigned int     GLuint;
typedef unsigned int     GLenum;
typedef float            GLfloat;
typedef float            GLclampf;
typedef double           GLdouble;
typedef double           GLclampd;
typedef char             GLchar;
typedef long long        GLintptr;
typedef long long        GLsizeiptr;

/* OpenGL function pointer typedefs (core profile 3.3) */
typedef void (APIENTRY * PFNGLCLEARPROC)(GLbitfield mask);
typedef void (APIENTRY * PFNGLCOLORMASKPROC)(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha);
typedef void (APIENTRY * PFNGLVIEWPORTPROC)(GLint x, GLint y, GLsizei width, GLsizei height);
typedef void (APIENTRY * PFNGLENABLEPROC)(GLenum cap);
typedef void (APIENTRY * PFNGLDISABLEPROC)(GLenum cap);
typedef void (APIENTRY * PFNGLBLENDFUNCPROC)(GLenum sfactor, GLenum dfactor);
typedef void (APIENTRY * PFNGLBLENDEQUATIONSEPARATEPROC)(GLenum modeRGB, GLenum modeAlpha);
typedef void (APIENTRY * PFNGLUSEPROGRAMPROC)(GLuint program);
typedef void (APIENTRY * PFNGLBINDVERTEXARRAYPROC)(GLuint vao);
typedef void (APIENTRY * PFNGLBINDBUFFERPROC)(GLenum target, GLuint buffer);
typedef void (APIENTRY * PFNGLBUFFERDATAPROC)(GLenum target, GLsizeiptr size, const void* data, GLenum usage);
typedef void (APIENTRY * PFNGLBUFFERSUBDATAPROC)(GLenum target, GLintptr offset, GLsizeiptr size, const void* data);
typedef void (APIENTRY * PFNGLGENVERTEXARRAYSPROC)(GLsizei n, GLuint* arrays);
typedef void (APIENTRY * PFNGLDELETEVERTEXARRAYSPROC)(GLsizei n, const GLuint* arrays);
typedef void (APIENTRY * PFNGLGENBUFFERSPROC)(GLsizei n, GLuint* buffers);
typedef void (APIENTRY * PFNGLDELETEBUFFERSPROC)(GLsizei n, const GLuint* buffers);
typedef void (APIENTRY * PFNGLENABLEVERTEXATTRIBARRAYPROC)(GLuint index);
typedef void (APIENTRY * PFNGLDISABLEVERTEXATTRIBARRAYPROC)(GLuint index);
typedef void (APIENTRY * PFNGLVERTEXATTRIBPOINTERPROC)(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer);
typedef void (APIENTRY * PFNGLDRAWARRAYSPROC)(GLenum mode, GLint first, GLsizei count);
typedef GLuint (APIENTRY * PFNGLCREATEPROGRAMPROC)(void);
typedef void (APIENTRY * PFNGLDELETEPROGRAMPROC)(GLuint program);
typedef GLuint (APIENTRY * PFNGLCREATESHADERPROC)(GLenum type);
typedef void (APIENTRY * PFNGLDELETESHADERPROC)(GLuint shader);
typedef void (APIENTRY * PFNGLSHADERSOURCEPROC)(GLuint shader, GLsizei count, const char* const* string, const GLint* length);
typedef void (APIENTRY * PFNGLCOMPILESHADERPROC)(GLuint shader);
typedef void (APIENTRY * PFNGLATTACHSHADERPROC)(GLuint program, GLuint shader);
typedef void (APIENTRY * PFNGLDETACHSHADERPROC)(GLuint program, GLuint shader);
typedef void (APIENTRY * PFNGLLINKPROGRAMPROC)(GLuint program);
typedef void (APIENTRY * PFNGLGETSHADERIVPROC)(GLuint shader, GLenum pname, GLint* params);
typedef void (APIENTRY * PFNGLGETSHADERINFOLOGPROC)(GLuint shader, GLsizei bufSize, GLsizei* length, char* infoLog);
typedef void (APIENTRY * PFNGLGETPROGRAMIVPROC)(GLuint program, GLenum pname, GLint* params);
typedef void (APIENTRY * PFNGLGETPROGRAMINFOLOGPROC)(GLuint program, GLsizei bufSize, GLsizei* length, char* infoLog);
typedef GLint (APIENTRY * PFNGLGETUNIFORMLOCATIONPROC)(GLuint program, const char* name);
typedef void (APIENTRY * PFNGLUNIFORMMATRIX4FVPROC)(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);
typedef void (APIENTRY * PFNGLUNIFORM4FPROC)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
typedef void (APIENTRY * PFNGLUNIFORM1IPROC)(GLint location, GLint v0);
typedef void (APIENTRY * PFNGLACTIVETEXTUREPROC)(GLenum texture);
typedef void (APIENTRY * PFNGLGENTEXTURESPROC)(GLsizei n, GLuint* textures);
typedef void (APIENTRY * PFNGLDELETETEXTURESPROC)(GLsizei n, const GLuint* textures);
typedef void (APIENTRY * PFNGLBINDTEXTUREPROC)(GLenum target, GLuint texture);
typedef void (APIENTRY * PFNGLTEXIMAGE2DPROC)(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void* pixels);
typedef void (APIENTRY * PFNGLTEXPARAMETERIPROC)(GLenum target, GLenum pname, GLint param);
typedef void (APIENTRY * PFNGLUNIFORM1FPROC)(GLint location, GLfloat v0);
typedef void (APIENTRY * PFNGLUNIFORM2FPROC)(GLint location, GLfloat v0, GLfloat v1);
typedef void (APIENTRY * PFNGLUNIFORM3FPROC)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2);
typedef void (APIENTRY * PFNGLUNIFORM4FVPROC)(GLint location, GLsizei count, const GLfloat* value);
typedef void (APIENTRY * PFNGLUNIFORMMATRIX3FVPROC)(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);
typedef void (APIENTRY * PFNGLGENERATEMIPMAPPROC)(GLenum target);
typedef void (APIENTRY * PFNGLPIXELSTOREIPROC)(GLenum pname, GLint param);
typedef void (APIENTRY * PFNGLCLEARCOLORPROC)(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
typedef GLenum (APIENTRY * PFNGLGETERRORPROC)(void);

typedef HGLRC (WINAPI * PFNWGLCREATECONTEXTATTRIBSARBPROC)(HDC hDC, HGLRC hShareContext, const int* attribList);
typedef BOOL (WINAPI * PFNWGLCHOOSEPIXELFORMATARBPROC)(HDC hdc, const int* piAttribIList, const FLOAT* pfAttribFList, UINT nMaxFormats, int* piFormats, UINT* nNumFormats);
typedef BOOL (WINAPI * PFNWGLSWAPINTERVALEXTPROC)(int interval);

/* OpenGL core function pointers */
static PFNGLCLEARPROC               glClear;
static PFNGLCOLORMASKPROC           glColorMask;
static PFNGLVIEWPORTPROC            glViewport;
static PFNGLENABLEPROC              glEnable;
static PFNGLDISABLEPROC             glDisable;
static PFNGLBLENDFUNCPROC           glBlendFunc;
static PFNGLBLENDEQUATIONSEPARATEPROC glBlendEquationSeparate;
static PFNGLUSEPROGRAMPROC          glUseProgram;
static PFNGLBINDVERTEXARRAYPROC     glBindVertexArray;
static PFNGLBINDBUFFERPROC          glBindBuffer;
static PFNGLBUFFERDATAPROC          glBufferData;
static PFNGLBUFFERSUBDATAPROC       glBufferSubData;
static PFNGLGENVERTEXARRAYSPROC     glGenVertexArrays;
static PFNGLDELETEVERTEXARRAYSPROC  glDeleteVertexArrays;
static PFNGLGENBUFFERSPROC          glGenBuffers;
static PFNGLDELETEBUFFERSPROC       glDeleteBuffers;
static PFNGLENABLEVERTEXATTRIBARRAYPROC glEnableVertexAttribArray;
static PFNGLDISABLEVERTEXATTRIBARRAYPROC glDisableVertexAttribArray;
static PFNGLVERTEXATTRIBPOINTERPROC glVertexAttribPointer;
static PFNGLDRAWARRAYSPROC          glDrawArrays;
static PFNGLCREATEPROGRAMPROC       glCreateProgram;
static PFNGLDELETEPROGRAMPROC       glDeleteProgram;
static PFNGLCREATESHADERPROC        glCreateShader;
static PFNGLDELETESHADERPROC        glDeleteShader;
static PFNGLSHADERSOURCEPROC        glShaderSource;
static PFNGLCOMPILESHADERPROC       glCompileShader;
static PFNGLATTACHSHADERPROC        glAttachShader;
static PFNGLDETACHSHADERPROC        glDetachShader;
static PFNGLLINKPROGRAMPROC         glLinkProgram;
static PFNGLGETSHADERIVPROC         glGetShaderiv;
static PFNGLGETSHADERINFOLOGPROC    glGetShaderInfoLog;
static PFNGLGETPROGRAMIVPROC        glGetProgramiv;
static PFNGLGETPROGRAMINFOLOGPROC   glGetProgramInfoLog;
static PFNGLGETUNIFORMLOCATIONPROC  glGetUniformLocation;
static PFNGLUNIFORMMATRIX4FVPROC    glUniformMatrix4fv;
static PFNGLUNIFORM4FPROC           glUniform4f;
static PFNGLUNIFORM1IPROC           glUniform1i;
static PFNGLACTIVETEXTUREPROC       glActiveTexture;
static PFNGLGENTEXTURESPROC         glGenTextures;
static PFNGLDELETETEXTURESPROC      glDeleteTextures;
static PFNGLBINDTEXTUREPROC         glBindTexture;
static PFNGLTEXIMAGE2DPROC          glTexImage2D;
static PFNGLTEXPARAMETERIPROC       glTexParameteri;
static PFNGLUNIFORM1FPROC           glUniform1f;
static PFNGLUNIFORM2FPROC           glUniform2f;
static PFNGLUNIFORM3FPROC           glUniform3f;
static PFNGLUNIFORM4FVPROC          glUniform4fv;
static PFNGLUNIFORMMATRIX3FVPROC    glUniformMatrix3fv;
static PFNGLGENERATEMIPMAPPROC      glGenerateMipmap;
static PFNGLPIXELSTOREIPROC         glPixelStorei;
static PFNGLCLEARCOLORPROC          glClearColor;
static PFNGLGETERRORPROC            glGetError;

/* WGL extension function pointers */
static PFNWGLCREATECONTEXTATTRIBSARBPROC wglCreateContextAttribsARB;
static PFNWGLCHOOSEPIXELFORMATARBPROC    wglChoosePixelFormatARB;
static PFNWGLSWAPINTERVALEXTPROC         wglSwapIntervalEXT;

/* OpenGL constants */
enum {
    GL_FALSE = 0,
    GL_TRUE = 1,
    GL_ARRAY_BUFFER = 0x8892,
    GL_ELEMENT_ARRAY_BUFFER = 0x8893,
    GL_STATIC_DRAW = 0x88E4,
    GL_DYNAMIC_DRAW = 0x88E8,
    GL_TRIANGLES = 0x0004,
    GL_TRIANGLE_STRIP = 0x0005,
    GL_LINES = 0x0001,
    GL_FLOAT = 0x1406,
    GL_UNSIGNED_BYTE = 0x1401,
    GL_UNSIGNED_SHORT = 0x1403,
    GL_RGBA = 0x1908,
    GL_RGBA8 = 0x8058,
    GL_BGRA = 0x80E1,
    GL_TEXTURE_2D = 0x0DE1,
    GL_TEXTURE0 = 0x84C0,
    GL_VERTEX_SHADER = 0x8B31,
    GL_FRAGMENT_SHADER = 0x8B30,
    GL_COMPILE_STATUS = 0x8B81,
    GL_LINK_STATUS = 0x8B82,
    GL_INFO_LOG_LENGTH = 0x8B84,
    GL_BLEND = 0x0BE2,
    GL_DEPTH_TEST = 0x0B71,
    GL_CULL_FACE = 0x0B44,
    GL_FRAMEBUFFER = 0x8D40,
    GL_COLOR_ATTACHMENT0 = 0x8CE0,
    GL_SRC_ALPHA = 0x0302,
    GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    GL_ONE = 1,
    GL_ZERO = 0,
    GL_FUNC_ADD = 0x8006,
    GL_TEXTURE_MIN_FILTER = 0x2801,
    GL_TEXTURE_MAG_FILTER = 0x2800,
    GL_NEAREST = 0x2600,
    GL_LINEAR = 0x2601,
    GL_TEXTURE_WRAP_S = 0x2802,
    GL_TEXTURE_WRAP_T = 0x2803,
    GL_CLAMP_TO_EDGE = 0x812F,
    GL_UNPACK_ALIGNMENT = 0x0CF5,
    GL_CURRENT_PROGRAM = 0x8B8D,
    GL_COLOR_BUFFER_BIT = 0x00004000,
    GL_NO_ERROR = 0,
};

enum {
    WGL_DRAW_TO_WINDOW_ARB = 0x2001,
    WGL_SUPPORT_OPENGL_ARB = 0x2010,
    WGL_DOUBLE_BUFFER_ARB = 0x2011,
    WGL_PIXEL_TYPE_ARB = 0x2013,
    WGL_TYPE_RGBA_ARB = 0x202B,
    WGL_COLOR_BITS_ARB = 0x2014,
    WGL_DEPTH_BITS_ARB = 0x2022,
    WGL_STENCIL_BITS_ARB = 0x2023,
    WGL_CONTEXT_MAJOR_VERSION_ARB = 0x2091,
    WGL_CONTEXT_MINOR_VERSION_ARB = 0x2092,
    WGL_CONTEXT_PROFILE_MASK_ARB = 0x9126,
    WGL_CONTEXT_CORE_PROFILE_BIT_ARB = 0x00000001,
    WGL_CONTEXT_FLAGS_ARB = 0x2094,
    WGL_CONTEXT_DEBUG_BIT_ARB = 0x0001,
};

/* Shader sources */
static const char* vertex_shader_src =
"#version 330 core\n"
"layout(location = 0) in vec2 a_pos;\n"
"layout(location = 1) in vec4 a_color;\n"
"layout(location = 2) in vec2 a_texcoord;\n"
"layout(location = 3) in float a_texture_enabled;\n"
"\n"
"out vec4 v_color;\n"
"out vec2 v_texcoord;\n"
"out float v_texture_enabled;\n"
"\n"
"uniform mat4 u_proj;\n"
"\n"
"void main() {\n"
"    gl_Position = u_proj * vec4(a_pos, 0.0, 1.0);\n"
"    v_color = a_color;\n"
"    v_texcoord = a_texcoord;\n"
"    v_texture_enabled = a_texture_enabled;\n"
"}\n";

static const char* fragment_shader_src =
"#version 330 core\n"
"in vec4 v_color;\n"
"in vec2 v_texcoord;\n"
"in float v_texture_enabled;\n"
"\n"
"out vec4 frag_color;\n"
"\n"
"uniform sampler2D u_tex;\n"
"uniform vec4 u_color;\n"
"uniform int u_use_solid_color;\n"
"\n"
"void main() {\n"
"    if (u_use_solid_color == 1) {\n"
"        frag_color = u_color;\n"
"    } else if (v_texture_enabled > 0.5) {\n"
"        vec4 tex = texture(u_tex, v_texcoord);\n"
"        frag_color = tex * v_color;\n"
"    } else {\n"
"        frag_color = v_color;\n"
"    }\n"
"}\n";

#define VERT_STRIDE_FLOATS 9
#define VERT_POS_OFFSET 0
#define VERT_COLOR_OFFSET 2
#define VERT_TEX_OFFSET 6
#define VERT_TEXEN_OFFSET 8

/* Batch buffer capacity (vertices) */
#define BATCH_MAX_VERTICES 65536

/* VRAM cache entry for PS1 texture pages and CLUTs */
#define VRAM_WIDTH 1024
#define VRAM_HEIGHT 512
#define MAX_VRAM_TEXTURES 256

typedef struct {
    GLuint tex_id;
    u16 tpage;        // Texture page (GPU register)
    u16 clut;         // CLUT position
    u16 x, y;         // VRAM position
    u16 w, h;         // Dimensions
    u8 bpp;           // BPP mode
    bool valid;
} VramTextureEntry;

typedef struct {
    HWND hwnd;
    HDC hdc;
    HGLRC hglrc;

    GLuint program;
    GLuint vao;
    GLuint vbo;
    GLuint white_tex;

    /* Cached uniform locations */
    GLint u_proj_loc;
    GLint u_color_loc;
    GLint u_solid_loc;
    GLint u_tex_loc;

    u32 width;
    u32 height;
    u32 ps1_width;
    u32 ps1_height;
    bool initialized;

    /* CPU-side vertex batch buffer */
    float* batch_verts;
    u32 batch_vertex_count;
    u32 batch_max_vertices;

    /* Current batch state (for state change detection) */
    GLuint current_texture;
    bool current_use_texture;
    bool current_semi_transparent;

    /* VRAM texture cache */
    VramTextureEntry vram_textures[MAX_VRAM_TEXTURES];
    u32 vram_texture_count;
} GpuState;

GpuState g_gfx = {0};

/* VRAM cache functions */
static GLuint vram_upload_texture(const u32* rgba_pixels, u16 w, u16 h);
static GLuint vram_find_texture(u16 tpage, u16 clut);
static void vram_cache_texture(u16 tpage, u16 clut, u16 x, u16 y, u16 w, u16 h, u8 bpp, GLuint tex_id);

/* Load an OpenGL function pointer via wglGetProcAddress */
static void* gl_load_proc(const char* name) {
    void* proc = (void*)wglGetProcAddress(name);
    if (!proc) {
        proc = (void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), name);
    }
    return proc;
}

static bool load_gl_functions(void) {
    glClear               = (PFNGLCLEARPROC)               gl_load_proc("glClear");
    glColorMask           = (PFNGLCOLORMASKPROC)           gl_load_proc("glColorMask");
    glViewport            = (PFNGLVIEWPORTPROC)            gl_load_proc("glViewport");
    glEnable              = (PFNGLENABLEPROC)              gl_load_proc("glEnable");
    glDisable             = (PFNGLDISABLEPROC)             gl_load_proc("glDisable");
    glBlendFunc           = (PFNGLBLENDFUNCPROC)           gl_load_proc("glBlendFunc");
    glBlendEquationSeparate = (PFNGLBLENDEQUATIONSEPARATEPROC)gl_load_proc("glBlendEquationSeparate");
    glUseProgram          = (PFNGLUSEPROGRAMPROC)          gl_load_proc("glUseProgram");
    glBindVertexArray     = (PFNGLBINDVERTEXARRAYPROC)     gl_load_proc("glBindVertexArray");
    glBindBuffer          = (PFNGLBINDBUFFERPROC)          gl_load_proc("glBindBuffer");
    glBufferData          = (PFNGLBUFFERDATAPROC)          gl_load_proc("glBufferData");
    glBufferSubData       = (PFNGLBUFFERSUBDATAPROC)       gl_load_proc("glBufferSubData");
    glGenVertexArrays     = (PFNGLGENVERTEXARRAYSPROC)     gl_load_proc("glGenVertexArrays");
    glDeleteVertexArrays  = (PFNGLDELETEVERTEXARRAYSPROC)  gl_load_proc("glDeleteVertexArrays");
    glGenBuffers          = (PFNGLGENBUFFERSPROC)          gl_load_proc("glGenBuffers");
    glDeleteBuffers       = (PFNGLDELETEBUFFERSPROC)       gl_load_proc("glDeleteBuffers");
    glEnableVertexAttribArray = (PFNGLENABLEVERTEXATTRIBARRAYPROC)gl_load_proc("glEnableVertexAttribArray");
    glDisableVertexAttribArray = (PFNGLDISABLEVERTEXATTRIBARRAYPROC)gl_load_proc("glDisableVertexAttribArray");
    glVertexAttribPointer = (PFNGLVERTEXATTRIBPOINTERPROC) gl_load_proc("glVertexAttribPointer");
    glDrawArrays          = (PFNGLDRAWARRAYSPROC)          gl_load_proc("glDrawArrays");
    glCreateProgram       = (PFNGLCREATEPROGRAMPROC)       gl_load_proc("glCreateProgram");
    glDeleteProgram       = (PFNGLDELETEPROGRAMPROC)       gl_load_proc("glDeleteProgram");
    glCreateShader        = (PFNGLCREATESHADERPROC)        gl_load_proc("glCreateShader");
    glDeleteShader        = (PFNGLDELETESHADERPROC)        gl_load_proc("glDeleteShader");
    glShaderSource        = (PFNGLSHADERSOURCEPROC)        gl_load_proc("glShaderSource");
    glCompileShader       = (PFNGLCOMPILESHADERPROC)       gl_load_proc("glCompileShader");
    glAttachShader        = (PFNGLATTACHSHADERPROC)        gl_load_proc("glAttachShader");
    glDetachShader        = (PFNGLDETACHSHADERPROC)        gl_load_proc("glDetachShader");
    glLinkProgram         = (PFNGLLINKPROGRAMPROC)         gl_load_proc("glLinkProgram");
    glGetShaderiv         = (PFNGLGETSHADERIVPROC)         gl_load_proc("glGetShaderiv");
    glGetShaderInfoLog    = (PFNGLGETSHADERINFOLOGPROC)    gl_load_proc("glGetShaderInfoLog");
    glGetProgramiv        = (PFNGLGETPROGRAMIVPROC)        gl_load_proc("glGetProgramiv");
    glGetProgramInfoLog   = (PFNGLGETPROGRAMINFOLOGPROC)   gl_load_proc("glGetProgramInfoLog");
    glGetUniformLocation  = (PFNGLGETUNIFORMLOCATIONPROC)  gl_load_proc("glGetUniformLocation");
    glUniformMatrix4fv    = (PFNGLUNIFORMMATRIX4FVPROC)    gl_load_proc("glUniformMatrix4fv");
    glUniform4f           = (PFNGLUNIFORM4FPROC)           gl_load_proc("glUniform4f");
    glUniform1i           = (PFNGLUNIFORM1IPROC)           gl_load_proc("glUniform1i");
    glActiveTexture       = (PFNGLACTIVETEXTUREPROC)       gl_load_proc("glActiveTexture");
    glGenTextures         = (PFNGLGENTEXTURESPROC)         gl_load_proc("glGenTextures");
    glDeleteTextures      = (PFNGLDELETETEXTURESPROC)      gl_load_proc("glDeleteTextures");
    glBindTexture         = (PFNGLBINDTEXTUREPROC)         gl_load_proc("glBindTexture");
    glTexImage2D          = (PFNGLTEXIMAGE2DPROC)          gl_load_proc("glTexImage2D");
    glTexParameteri       = (PFNGLTEXPARAMETERIPROC)       gl_load_proc("glTexParameteri");
    glUniform1f           = (PFNGLUNIFORM1FPROC)           gl_load_proc("glUniform1f");
    glUniform2f           = (PFNGLUNIFORM2FPROC)           gl_load_proc("glUniform2f");
    glUniform3f           = (PFNGLUNIFORM3FPROC)           gl_load_proc("glUniform3f");
    glUniform4fv          = (PFNGLUNIFORM4FVPROC)          gl_load_proc("glUniform4fv");
    glUniformMatrix3fv    = (PFNGLUNIFORMMATRIX3FVPROC)    gl_load_proc("glUniformMatrix3fv");
    glGenerateMipmap      = (PFNGLGENERATEMIPMAPPROC)      gl_load_proc("glGenerateMipmap");
    glPixelStorei         = (PFNGLPIXELSTOREIPROC)         gl_load_proc("glPixelStorei");
    glClearColor          = (PFNGLCLEARCOLORPROC)          gl_load_proc("glClearColor");
    glGetError            = (PFNGLGETERRORPROC)            gl_load_proc("glGetError");

    wglCreateContextAttribsARB = (PFNWGLCREATECONTEXTATTRIBSARBPROC)gl_load_proc("wglCreateContextAttribsARB");
    wglChoosePixelFormatARB    = (PFNWGLCHOOSEPIXELFORMATARBPROC)gl_load_proc("wglChoosePixelFormatARB");
    wglSwapIntervalEXT         = (PFNWGLSWAPINTERVALEXTPROC)gl_load_proc("wglSwapIntervalEXT");

    if (!glClear || !glCreateProgram || !glUseProgram || !glDrawArrays || !glGenBuffers ||
        !glBindBuffer || !glBufferData || !glGenVertexArrays || !glBindVertexArray ||
        !glEnableVertexAttribArray || !glVertexAttribPointer || !glLinkProgram ||
        !glCompileShader || !glAttachShader || !glCreateShader) {
        CR_LOG(CR_LOG_ERROR, "Failed to load critical OpenGL functions");
        return false;
    }
    return true;
}

static GLuint compile_shader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE) {
        GLint len = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        if (len > 1) {
            char* log = (char*)malloc(len);
            glGetShaderInfoLog(shader, len, NULL, log);
            CR_LOG(CR_LOG_ERROR, "Shader compile error: %s", log);
            free(log);
        }
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint link_program(GLuint vs, GLuint fs) {
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);

    GLint status = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &status);
    if (status == GL_FALSE) {
        GLint len = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
        if (len > 1) {
            char* log = (char*)malloc(len);
            glGetProgramInfoLog(prog, len, NULL, log);
            CR_LOG(CR_LOG_ERROR, "Program link error: %s", log);
            free(log);
        }
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static bool create_wgl_context(HWND hwnd) {
    HDC tmp_hdc = GetDC(hwnd);
    if (!tmp_hdc) return false;

    PIXELFORMATDESCRIPTOR pfd = {0};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    int pf = ChoosePixelFormat(tmp_hdc, &pfd);
    if (pf == 0) {
        ReleaseDC(hwnd, tmp_hdc);
        return false;
    }
    if (!SetPixelFormat(tmp_hdc, pf, &pfd)) {
        ReleaseDC(hwnd, tmp_hdc);
        return false;
    }

    HGLRC tmp_ctx = wglCreateContext(tmp_hdc);
    if (!tmp_ctx) {
        ReleaseDC(hwnd, tmp_hdc);
        return false;
    }
    if (!wglMakeCurrent(tmp_hdc, tmp_ctx)) {
        wglDeleteContext(tmp_ctx);
        ReleaseDC(hwnd, tmp_hdc);
        return false;
    }

    wglCreateContextAttribsARB = (PFNWGLCREATECONTEXTATTRIBSARBPROC)wglGetProcAddress("wglCreateContextAttribsARB");
    wglChoosePixelFormatARB    = (PFNWGLCHOOSEPIXELFORMATARBPROC)wglGetProcAddress("wglChoosePixelFormatARB");
    wglSwapIntervalEXT         = (PFNWGLSWAPINTERVALEXTPROC)wglGetProcAddress("wglSwapIntervalEXT");

    if (wglCreateContextAttribsARB && wglChoosePixelFormatARB) {
        int attribs[] = {
            WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
            WGL_CONTEXT_MINOR_VERSION_ARB, 3,
            WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            WGL_CONTEXT_FLAGS_ARB, 0,
            0
        };

        int pf_attribs[] = {
            WGL_DRAW_TO_WINDOW_ARB, GL_TRUE,
            WGL_SUPPORT_OPENGL_ARB, GL_TRUE,
            WGL_DOUBLE_BUFFER_ARB, GL_TRUE,
            WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
            WGL_COLOR_BITS_ARB, 32,
            WGL_DEPTH_BITS_ARB, 24,
            WGL_STENCIL_BITS_ARB, 8,
            0
        };

        int num_formats = 0;
        int chosen_pf = 0;
        if (wglChoosePixelFormatARB(tmp_hdc, pf_attribs, NULL, 1, &chosen_pf, (UINT*)&num_formats) && num_formats > 0) {
            SetPixelFormat(tmp_hdc, chosen_pf, &pfd);
        }

        HGLRC new_ctx = wglCreateContextAttribsARB(tmp_hdc, NULL, attribs);
        if (new_ctx) {
            wglMakeCurrent(NULL, NULL);
            wglDeleteContext(tmp_ctx);
            tmp_ctx = new_ctx;
        }
    }

    g_gfx.hdc = tmp_hdc;
    g_gfx.hglrc = tmp_ctx;
    if (!wglMakeCurrent(tmp_hdc, tmp_ctx)) {
        return false;
    }

    if (!load_gl_functions()) {
        return false;
    }

    return true;
}

static GLuint create_white_texture(void) {
    u32 white = 0xFFFFFFFF;
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

/* Update orthographic projection matrix for PS1 coordinate space */
static void update_projection_matrix(void) {
    float proj[16] = {
        2.0f / (float)g_gfx.ps1_width, 0, 0, 0,
        0, -2.0f / (float)g_gfx.ps1_height, 0, 0,
        0, 0, -1, 0,
        -1, 1, 0, 1
    };
    glUniformMatrix4fv(g_gfx.u_proj_loc, 1, GL_FALSE, proj);
}

/* Alias for compatibility with expected function name */
static inline void gpu_update_projection(void) {
    update_projection_matrix();
}

/* Flush the current vertex batch */
static void gpu_flush_batch(void) {
    if (!g_gfx.initialized || g_gfx.batch_vertex_count == 0) return;

    /* Bind GL state needed for the batch renderer */
    glUseProgram(g_gfx.program);
    glBindVertexArray(g_gfx.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_gfx.vbo);
    if (g_gfx.current_texture) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_gfx.current_texture);
    }
    gpu_update_projection();

    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    g_gfx.batch_vertex_count * sizeof(float) * VERT_STRIDE_FLOATS,
                    g_gfx.batch_verts);

    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g_gfx.batch_vertex_count);

    GLenum err = glGetError();
        /* Log the first call, then only errors, at most every 120 calls */
        gpu_flush_call_counter++;
        bool should_log = false;
        if (!gpu_flush_logged_first) {
            should_log = true;
            gpu_flush_logged_first = true;
        } else if (err != GL_NO_ERROR && gpu_flush_call_counter % 120 == 0) {
            should_log = true;
        }
        if (should_log) {
        if (err != GL_NO_ERROR) {
            CR_LOG(CR_LOG_WARN, "gpu_flush_batch: %u vertices, tex=%u, GL error=0x%04X",
                   g_gfx.batch_vertex_count, g_gfx.current_texture, err);
        } else {
            CR_LOG(CR_LOG_INFO, "gpu_flush_batch: %u vertices, tex=%u, OK",
                   g_gfx.batch_vertex_count, g_gfx.current_texture);
        }
    }

    g_gfx.batch_vertex_count = 0;
}

/* Ensure batch has space for additional vertices, flush if needed */
static bool gpu_ensure_batch_space(u32 needed_vertices) {
    if (g_gfx.batch_vertex_count + needed_vertices > g_gfx.batch_max_vertices) {
        gpu_flush_batch();
        return true;
    }
    return false;
}

/* Add a vertex to the batch buffer */
static void gpu_batch_add_vertex(float x, float y, float r, float g, float b, float a,
                                  float u, float v, float tex_enabled) {
    u32 idx = g_gfx.batch_vertex_count * VERT_STRIDE_FLOATS;
    g_gfx.batch_verts[idx + VERT_POS_OFFSET]     = x;
    g_gfx.batch_verts[idx + VERT_POS_OFFSET + 1] = y;
    g_gfx.batch_verts[idx + VERT_COLOR_OFFSET]     = r;
    g_gfx.batch_verts[idx + VERT_COLOR_OFFSET + 1] = g;
    g_gfx.batch_verts[idx + VERT_COLOR_OFFSET + 2] = b;
    g_gfx.batch_verts[idx + VERT_COLOR_OFFSET + 3] = a;
    g_gfx.batch_verts[idx + VERT_TEX_OFFSET]     = u;
    g_gfx.batch_verts[idx + VERT_TEX_OFFSET + 1] = v;
    g_gfx.batch_verts[idx + VERT_TEXEN_OFFSET]   = tex_enabled;
    g_gfx.batch_vertex_count++;
}

/* Add a triangle (3 vertices) to batch */
static void gpu_batch_triangle(float x0, float y0, float r0, float g0, float b0, float a0, float u0, float v0,
                                float x1, float y1, float r1, float g1, float b1, float a1, float u1, float v1,
                                float x2, float y2, float r2, float g2, float b2, float a2, float u2, float v2,
                                float tex_enabled) {
    gpu_batch_add_vertex(x0, y0, r0, g0, b0, a0, u0, v0, tex_enabled);
    gpu_batch_add_vertex(x1, y1, r1, g1, b1, a1, u1, v1, tex_enabled);
    gpu_batch_add_vertex(x2, y2, r2, g2, b2, a2, u2, v2, tex_enabled);
}

/* Add a quad as 2 triangles (6 vertices) to batch - PS1 order: V0(top-left), V1(top-right), V2(bottom-left), V3(bottom-right) */
static void gpu_batch_quad(float x0, float y0, float r0, float g0, float b0, float a0, float u0, float v0,
                            float x1, float y1, float r1, float g1, float b1, float a1, float u1, float v1,
                            float x2, float y2, float r2, float g2, float b2, float a2, float u2, float v2,
                            float x3, float y3, float r3, float g3, float b3, float a3, float u3, float v3,
                            float tex_enabled) {
    /* Triangle 1: V0, V1, V2 */
    gpu_batch_triangle(x0, y0, r0, g0, b0, a0, u0, v0,
                       x1, y1, r1, g1, b1, a1, u1, v1,
                       x2, y2, r2, g2, b2, a2, u2, v2,
                       tex_enabled);
    /* Triangle 2: V1, V3, V2 */
    gpu_batch_triangle(x1, y1, r1, g1, b1, a1, u1, v1,
                       x3, y3, r3, g3, b3, a3, u3, v3,
                       x2, y2, r2, g2, b2, a2, u2, v2,
                       tex_enabled);
}

/* Add a rectangle as 2 triangles (6 vertices) */
static void gpu_batch_rect(float x, float y, float w, float h,
                            float r, float g, float b, float a,
                            float u, float v, float tex_enabled) {
    gpu_batch_quad(x, y, r, g, b, a, u, v,
                   x + w, y, r, g, b, a, u, v,
                   x, y + h, r, g, b, a, u, v,
                   x + w, y + h, r, g, b, a, u, v,
                   tex_enabled);
}

/* Bind texture and set blend state if changed */
static void gpu_set_batch_state(GLuint texture, bool use_texture, bool semi_transparent) {
    if (texture != g_gfx.current_texture || use_texture != g_gfx.current_use_texture ||
        semi_transparent != g_gfx.current_semi_transparent) {
        gpu_flush_batch();

        if (use_texture) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texture);
            glUniform1i(g_gfx.u_tex_loc, 0);
            glUniform1i(g_gfx.u_solid_loc, 0);
        } else {
            glBindTexture(GL_TEXTURE_2D, 0);
            /* Use per-vertex colors (frag_color = v_color), not u_color uniform */
            glUniform1i(g_gfx.u_solid_loc, 0);
        }

        if (semi_transparent) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glDisable(GL_BLEND);
        }

        g_gfx.current_texture = texture;
        g_gfx.current_use_texture = use_texture;
        g_gfx.current_semi_transparent = semi_transparent;
    }
}

/* Extract RGB from PS1 color word */
static void ps1_color_to_float(u32 color_word, float* r, float* g, float* b) {
    *r = (float)(color_word & 0xFF);
    *g = (float)((color_word >> 8) & 0xFF);
    *b = (float)((color_word >> 16) & 0xFF);
}

bool gpu_init(RenderBackend backend, void* window_handle, u32 width, u32 height) {
    if (g_gfx.initialized) return true;

    g_gfx.hwnd = (HWND)window_handle;
    g_gfx.width = width;
    g_gfx.height = height;
    g_gfx.ps1_width = 320;  /* Default PS1 resolution */
    g_gfx.ps1_height = 240;

    if (!create_wgl_context(g_gfx.hwnd)) {
        CR_LOG(CR_LOG_ERROR, "Failed to create OpenGL context");
        return false;
    }

    CR_LOG(CR_LOG_INFO, "OpenGL renderer initialized");

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_shader_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fragment_shader_src);
    if (!vs || !fs) {
        CR_LOG(CR_LOG_ERROR, "Failed to compile shaders");
        return false;
    }
    g_gfx.program = link_program(vs, fs);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!g_gfx.program) {
        CR_LOG(CR_LOG_ERROR, "Failed to link shader program");
        return false;
    }

    /* Cache uniform locations */
    g_gfx.u_proj_loc = glGetUniformLocation(g_gfx.program, "u_proj");
    g_gfx.u_color_loc = glGetUniformLocation(g_gfx.program, "u_color");
    g_gfx.u_solid_loc = glGetUniformLocation(g_gfx.program, "u_use_solid_color");
    g_gfx.u_tex_loc = glGetUniformLocation(g_gfx.program, "u_tex");

    glGenVertexArrays(1, &g_gfx.vao);
    glGenBuffers(1, &g_gfx.vbo);

    glBindVertexArray(g_gfx.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_gfx.vbo);
    glBufferData(GL_ARRAY_BUFFER, BATCH_MAX_VERTICES * VERT_STRIDE_FLOATS * sizeof(float), NULL, GL_DYNAMIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, VERT_STRIDE_FLOATS * sizeof(float), (void*)(VERT_POS_OFFSET * sizeof(float)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, VERT_STRIDE_FLOATS * sizeof(float), (void*)(VERT_COLOR_OFFSET * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VERT_STRIDE_FLOATS * sizeof(float), (void*)(VERT_TEX_OFFSET * sizeof(float)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, VERT_STRIDE_FLOATS * sizeof(float), (void*)(VERT_TEXEN_OFFSET * sizeof(float)));

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    /* Allocate CPU-side batch buffer */
    g_gfx.batch_verts = (float*)malloc(BATCH_MAX_VERTICES * VERT_STRIDE_FLOATS * sizeof(float));
    if (!g_gfx.batch_verts) {
        CR_LOG(CR_LOG_ERROR, "Failed to allocate batch buffer");
        return false;
    }
    g_gfx.batch_max_vertices = BATCH_MAX_VERTICES;
    g_gfx.batch_vertex_count = 0;
    g_gfx.current_texture = 0;
    g_gfx.current_use_texture = false;
    g_gfx.current_semi_transparent = false;

    g_gfx.white_tex = create_white_texture();

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);

    g_gfx.initialized = true;

    if (wglSwapIntervalEXT) {
        wglSwapIntervalEXT(1);
    }

    CR_LOG(CR_LOG_INFO, "  Resolution: %ux%u (PS1: %ux%u)", width, height, g_gfx.ps1_width, g_gfx.ps1_height);
    return true;
}

void gpu_shutdown(void) {
    if (!g_gfx.initialized) return;

    if (g_gfx.batch_verts) {
        free(g_gfx.batch_verts);
        g_gfx.batch_verts = NULL;
    }

    if (g_gfx.white_tex) {
        glDeleteTextures(1, &g_gfx.white_tex);
        g_gfx.white_tex = 0;
    }
    if (g_gfx.vbo) {
        glDeleteBuffers(1, &g_gfx.vbo);
        g_gfx.vbo = 0;
    }
    if (g_gfx.vao) {
        glDeleteVertexArrays(1, &g_gfx.vao);
        g_gfx.vao = 0;
    }
    if (g_gfx.program) {
        glDeleteProgram(g_gfx.program);
        g_gfx.program = 0;
    }

    if (g_gfx.hglrc) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(g_gfx.hglrc);
        g_gfx.hglrc = NULL;
    }
    if (g_gfx.hdc) {
        ReleaseDC(g_gfx.hwnd, g_gfx.hdc);
        g_gfx.hdc = NULL;
    }

    g_gfx.hwnd = NULL;
    g_gfx.initialized = false;
    CR_LOG(CR_LOG_INFO, "GPU shutdown");
}

void gpu_begin_frame(void) {
    if (!g_gfx.initialized) return;
    glViewport(0, 0, (GLsizei)g_gfx.width, (GLsizei)g_gfx.height);
    glUseProgram(g_gfx.program);
    glBindVertexArray(g_gfx.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_gfx.vbo);

    /* Update projection matrix for PS1 coordinate space */
    update_projection_matrix();

    /* Reset batch state */
    g_gfx.batch_vertex_count = 0;
    g_gfx.current_texture = 0;
    g_gfx.current_use_texture = false;
    g_gfx.current_semi_transparent = false;
}

void gpu_end_frame(void) {
    if (!g_gfx.initialized) return;
    gpu_flush_batch();
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
}

void gpu_clear(u8 r, u8 g, u8 b) {
    if (!g_gfx.initialized) return;
    glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void gpu_present(bool vsync) {
    if (!g_gfx.initialized) return;
    if (wglSwapIntervalEXT) {
        wglSwapIntervalEXT(vsync ? 1 : 0);
    }
    SwapBuffers(g_gfx.hdc);
}

/* Shows one complete RGBA8888 image (R in the low byte), scaled to the largest
 * area of the window with the given aspect ratio, and paces the frames. */
static bool g_smooth = false, g_integer = false;
static int  g_area[4];                          // of the window, filled by the last picture

void gpu_set_smooth(bool smooth) { g_smooth = smooth; }
void gpu_set_integer_scaling(bool on) { g_integer = on; }

void* gpu_gl_proc(const char* name) { return gl_load_proc(name); }

bool gpu_present_area(double aspect, u32 columns, u32 rows, int* x, int* y, int* w, int* h) {
    RECT rc;
    if (GetClientRect(g_gfx.hwnd, &rc) && rc.right > 0 && rc.bottom > 0) {
        g_gfx.width = (u32)rc.right;
        g_gfx.height = (u32)rc.bottom;
    }
    u32 vw = g_gfx.width, vh = g_gfx.height;
    if (vw > vh * aspect) vw = (u32)(vh * aspect); else vh = (u32)(vw / aspect);
    // Whole pixels: always in height, in width too if those of the picture are square
    const bool whole = g_integer && columns && rows && vh >= rows;
    if (whole) {
        const u32 times = vh / rows;
        vh = rows * times;
        vw = fabs((double)columns / rows - aspect) < 0.02 ? columns * times : (u32)(vh * aspect + 0.5);
    }
    *x = (int)(g_gfx.width - vw) / 2;
    *y = (int)(g_gfx.height - vh) / 2;
    *w = (int)vw;
    *h = (int)vh;
    if (columns) { g_area[0] = *x; g_area[1] = *y; g_area[2] = *w; g_area[3] = *h; }
    return whole;
}

void gpu_present_end(double fps) {
    frame_pacer_driver(true);
    overlay_draw(g_area[0], g_area[1], g_area[2], g_area[3], (int)g_gfx.height);
    frame_pacer_driver(false);
    frame_pacer_present(g_gfx.hwnd, g_gfx.hdc, fps);
}

void gpu_present_image(const u32* rgba, u32 w, u32 h, double aspect, double fps) {
    static GLuint tex = 0;
    if (!g_gfx.initialized || !rgba || !w || !h) return;

    // Movies, among others, do not go through the hardware renderer even when it is on
    hires_release();
    int vx, vy, vw, vh;
    const bool smooth = !gpu_present_area(aspect, w, h, &vx, &vy, &vw, &vh) && g_smooth;
    frame_pacer_driver(true);

    if (!tex) tex = vram_upload_texture(rgba, (u16)w, (u16)h);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);

    gpu_clear(0, 0, 0);
    glViewport(vx, vy, vw, vh);
    glUseProgram(g_gfx.program);
    gpu_set_batch_state(tex, true, false);
    const float x1 = (float)g_gfx.ps1_width, y1 = (float)g_gfx.ps1_height;
    gpu_batch_quad(0, 0, 1, 1, 1, 1, 0, 0,  x1, 0, 1, 1, 1, 1, 1, 0,
                   0, y1, 1, 1, 1, 1, 0, 1,  x1, y1, 1, 1, 1, 1, 1, 1, 1.0f);
    gpu_flush_batch();
    frame_pacer_driver(false);
    gpu_present_end(fps);
}

void gpu_resize(u32 width, u32 height) {
    if (!g_gfx.initialized) return;
    g_gfx.width = width;
    g_gfx.height = height;
    glViewport(0, 0, (GLsizei)width, (GLsizei)height);
    CR_LOG(CR_LOG_INFO, "  Resized: %ux%u", width, height);
}

void gpu_get_dimensions(u32* width, u32* height) {
    if (!g_gfx.initialized) {
        if (width) *width = 0;
        if (height) *height = 0;
        return;
    }
    if (width) *width = g_gfx.width;
    if (height) *height = g_gfx.height;
}

const char* gpu_get_backend_name(void) {
    return "OpenGL";
}

/* Set PS1 logical resolution for projection matrix */
void gpu_set_ps1_resolution(u32 w, u32 h) {
    if (!g_gfx.initialized) return;
    g_gfx.ps1_width = w ? w : 320;
    g_gfx.ps1_height = h ? h : 240;
    CR_LOG(CR_LOG_INFO, "  PS1 resolution set to: %ux%u", g_gfx.ps1_width, g_gfx.ps1_height);
}

/* PS1 GP0 packet parsing and rendering */
void gpu_submit_primitive(u32* packet, u32 size_in_words) {
    if (!g_gfx.initialized || !packet || size_in_words < 1) return;

    u32 cmd = packet[0];
    u8 cmd_byte = (cmd >> 24) & 0xFF;

    /* Decode command byte bits per PS1 GPU spec */
    bool gouraud = (cmd_byte & 0x10) != 0;      /* Bit 4: Gouraud (per-vertex color) */
    bool is_quad = (cmd_byte & 0x08) != 0;      /* Bit 3: Quad (4 vertices) vs Triangle (3) */
    bool textured = (cmd_byte & 0x04) != 0;     /* Bit 2: Textured */
    bool semi_transparent = (cmd_byte & 0x02) != 0; /* Bit 1: Semi-transparent */
    bool raw_texture = (cmd_byte & 0x01) != 0;  /* Bit 0: Raw texture (no modulation) */

    u32 vertex_count = is_quad ? 4 : 3;

    /* Determine base color for flat shading from packet[0] (PS1: R|G<<8|B<<16) */
    float base_r = 1.0f, base_g = 1.0f, base_b = 1.0f, base_a = 1.0f;
    if (!gouraud) {
        ps1_color_to_float(cmd, &base_r, &base_g, &base_b);
        base_a = 1.0f;
    }

    /* Texture state */
    u32 clut = 0;
    u32 tpage = 0;
    GLuint texture_id = g_gfx.white_tex;

    u32 word_idx = 1;

    /* Per-vertex arrays */
    float vx[4] = {0}, vy[4] = {0};
    float vr[4] = {base_r}, vg[4] = {base_g}, vb[4] = {base_b}, va[4] = {base_a};
    float vu[4] = {0}, vv[4] = {0};

    /* --- Parse vertices per PS1 hardware spec --- */

    if (gouraud && textured) {
        /* Gouraud Textured: w0 = color0, V0(pos), V0(uv+clut), then (colorN, VN(pos), VN(uv+tpage)) */
        /* V0: color from packet[0], position at word_idx, UV at word_idx+1 */
        for (u32 i = 0; i < vertex_count; i++) {
            if (i == 0) {
                /* V0: position then UV */
                if (word_idx + 1 >= size_in_words) break;
                u32 pos = packet[word_idx++];
                u32 uv = packet[word_idx++];
                vx[i] = (float)(s16)(pos & 0xFFFF);
                vy[i] = (float)(s16)(pos >> 16);
                vu[i] = (float)(uv & 0xFF) / 256.0f;
                vv[i] = (float)((uv >> 8) & 0xFF) / 256.0f;
                clut = (uv >> 16) & 0xFFFF;
                /* vr[0], vg[0], vb[0] already = base_r/g/b from packet[0] */
            } else {
                /* V1-V3: color, position, UV */
                if (word_idx + 2 >= size_in_words) break;
                u32 color = packet[word_idx++];
                u32 pos = packet[word_idx++];
                u32 uv = packet[word_idx++];
                ps1_color_to_float(color, &vr[i], &vg[i], &vb[i]);
                va[i] = 1.0f;
                vx[i] = (float)(s16)(pos & 0xFFFF);
                vy[i] = (float)(s16)(pos >> 16);
                vu[i] = (float)(uv & 0xFF) / 256.0f;
                vv[i] = (float)((uv >> 8) & 0xFF) / 256.0f;
                if (i == 1) {
                    tpage = (uv >> 16) & 0xFFFF;
                }
            }
        }
    } else if (gouraud && !textured) {
        /* Gouraud Untextured: w0 = color0, V0(pos), then (colorN, VN(pos)) */
        /* V0: color from packet[0], position at word_idx */
        for (u32 i = 0; i < vertex_count; i++) {
            if (i == 0) {
                if (word_idx >= size_in_words) break;
                u32 pos = packet[word_idx++];
                vx[i] = (float)(s16)(pos & 0xFFFF);
                vy[i] = (float)(s16)(pos >> 16);
                /* vr[0], vg[0], vb[0] already = base_r/g/b from packet[0] */
            } else {
                if (word_idx + 1 >= size_in_words) break;
                u32 color = packet[word_idx++];
                u32 pos = packet[word_idx++];
                ps1_color_to_float(color, &vr[i], &vg[i], &vb[i]);
                va[i] = 1.0f;
                vx[i] = (float)(s16)(pos & 0xFFFF);
                vy[i] = (float)(s16)(pos >> 16);
            }
        }
    } else if (!gouraud && textured) {
        /* Flat Textured: w0 = color, then per vertex: (Y<<16|X) and (CLUT/TPAGE/pad<<16|V<<8|U) */
        /* All vertices share base color from packet[0] */
        for (u32 i = 0; i < vertex_count; i++) {
            if (word_idx + 1 >= size_in_words) break;
            u32 pos = packet[word_idx++];
            u32 uv = packet[word_idx++];
            vx[i] = (float)(s16)(pos & 0xFFFF);
            vy[i] = (float)(s16)(pos >> 16);
            vu[i] = (float)(uv & 0xFF) / 256.0f;
            vv[i] = (float)((uv >> 8) & 0xFF) / 256.0f;
            if (i == 0) {
                clut = (uv >> 16) & 0xFFFF;
            } else if (i == 1) {
                tpage = (uv >> 16) & 0xFFFF;
            }
        }
    } else {
        /* Flat Untextured: w0 = color, then 1 word (Y<<16|X) per vertex */
        for (u32 i = 0; i < vertex_count; i++) {
            if (word_idx >= size_in_words) break;
            u32 pos = packet[word_idx++];
            vx[i] = (float)(s16)(pos & 0xFFFF);
            vy[i] = (float)(s16)(pos >> 16);
            /* vr/g/b already = base_r/g/b from packet[0] */
        }
    }

    /* Normalize colors based on PS1 modulation rules */
    for (u32 i = 0; i < vertex_count; i++) {
        if (textured) {
            if (raw_texture) {
                /* Raw texture: no modulation, pass white */
                vr[i] = vg[i] = vb[i] = 1.0f;
            } else {
                /* Modulated texture: PS1 uses 0x80 (128) as 1.0 */
                vr[i] /= 128.0f;
                vg[i] /= 128.0f;
                vb[i] /= 128.0f;
            }
        } else {
            /* Untextured: normalize by 255 */
            vr[i] /= 255.0f;
            vg[i] /= 255.0f;
            vb[i] /= 255.0f;
        }
    }

    /* Lookup VRAM texture for textured primitives */
    if (textured) {
        texture_id = gpu_vram_lookup_texture((u16)tpage, (u16)clut);
    }

    /* Set batch state (texture + blend) */
    gpu_set_batch_state(texture_id, textured, semi_transparent);

    /* Ensure batch space */
    u32 needed = is_quad ? 6 : 3;
    gpu_ensure_batch_space(needed);

    /* Emit as triangles */
    if (is_quad) {
        /* PS1 order: V0(top-left), V1(top-right), V2(bottom-left), V3(bottom-right) */
        /* Triangle 1: V0, V1, V2 */
        /* Triangle 2: V1, V3, V2 */
        gpu_batch_quad(vx[0], vy[0], vr[0], vg[0], vb[0], va[0], vu[0], vv[0],
                       vx[1], vy[1], vr[1], vg[1], vb[1], va[1], vu[1], vv[1],
                       vx[2], vy[2], vr[2], vg[2], vb[2], va[2], vu[2], vv[2],
                       vx[3], vy[3], vr[3], vg[3], vb[3], va[3], vu[3], vv[3],
                       textured ? 1.0f : 0.0f);
    } else {
        gpu_batch_triangle(vx[0], vy[0], vr[0], vg[0], vb[0], va[0], vu[0], vv[0],
                           vx[1], vy[1], vr[1], vg[1], vb[1], va[1], vu[1], vv[1],
                           vx[2], vy[2], vr[2], vg[2], vb[2], va[2], vu[2], vv[2],
                           textured ? 1.0f : 0.0f);
    }
}

GpuTexture* gpu_texture_create(const u8* rgba_pixels, u32 width, u32 height) {
    if (!g_gfx.initialized || !rgba_pixels || width == 0 || height == 0) return NULL;

    GpuTexture* tex = (GpuTexture*)calloc(1, sizeof(GpuTexture));
    if (!tex) return NULL;

    glGenTextures(1, &tex->id);
    glBindTexture(GL_TEXTURE_2D, tex->id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels);
    glBindTexture(GL_TEXTURE_2D, 0);

    tex->width = width;
    tex->height = height;
    tex->has_clut = false;
    return tex;
}

void gpu_texture_bind(const GpuTexture* tex, u32 unit) {
    if (!g_gfx.initialized || !tex) return;
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, tex->id);
}

void gpu_texture_destroy(GpuTexture* tex) {
    if (!tex) return;
    if (tex->id) {
        glDeleteTextures(1, &tex->id);
    }
    free(tex);
}

/* Upload RGBA32 pixels to GPU as texture, return texture ID */
static GLuint vram_upload_texture(const u32* rgba_pixels, u16 w, u16 h) {
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, (const void*)rgba_pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

/* Find cached texture by TPAGE and CLUT */
static GLuint vram_find_texture(u16 tpage, u16 clut) {
    for (u32 i = 0; i < g_gfx.vram_texture_count; i++) {
        VramTextureEntry* entry = &g_gfx.vram_textures[i];
        if (entry->valid && entry->tpage == tpage && entry->clut == clut) {
            return entry->tex_id;
        }
    }
    return 0;
}

/* Cache a texture in VRAM lookup table */
static void vram_cache_texture(u16 tpage, u16 clut, u16 x, u16 y, u16 w, u16 h, u8 bpp, GLuint tex_id) {
    if (g_gfx.vram_texture_count >= MAX_VRAM_TEXTURES) {
        CR_LOG(CR_LOG_WARN, "VRAM texture cache full, cannot cache TPAGE=0x%04X CLUT=0x%04X", tpage, clut);
        return;
    }
    
    VramTextureEntry* entry = &g_gfx.vram_textures[g_gfx.vram_texture_count++];
    entry->tex_id = tex_id;
    entry->tpage = tpage;
    entry->clut = clut;
    entry->x = x;
    entry->y = y;
    entry->w = w;
    entry->h = h;
    entry->bpp = bpp;
    entry->valid = true;
    
    CR_LOG(CR_LOG_DEBUG, "VRAM cache: TPAGE=0x%04X CLUT=0x%04X @ (%d,%d) %dx%d bpp=%d -> tex=%u",
           tpage, clut, x, y, w, h, bpp, tex_id);
}

/* Upload a TIM image to VRAM at specified position, return GL texture ID */
u32 gpu_vram_upload_tim(const TimImage* tim, u16 vram_x, u16 vram_y) {
    if (!g_gfx.initialized || !tim || !tim->pixels) {
        CR_LOG(CR_LOG_ERROR, "gpu_vram_upload_tim: invalid arguments");
        return 0;
    }
    
    // Calculate TPAGE from VRAM position (PS1: TPAGE = (y/256)*16 + (x/64))
    u16 tpage = (u16)((vram_y / 256) * 16 + (vram_x / 64));
    // CLUT position from TIM header
    u16 clut = 0;
    if (tim->has_clut) {
        clut = (u16)((tim->clut_y / 256) * 16 + (tim->clut_x / 16));
    }
    
    // Check if already cached
    GLuint existing = vram_find_texture(tpage, clut);
    if (existing) {
        CR_LOG(CR_LOG_INFO, "VRAM texture already cached: TPAGE=0x%04X CLUT=0x%04X", tpage, clut);
        return existing;
    }
    
    // Upload to GPU
    GLuint tex_id = vram_upload_texture(tim->pixels, tim->width, tim->height);
    if (!tex_id) {
        CR_LOG(CR_LOG_ERROR, "Failed to upload TIM to VRAM");
        return 0;
    }
    
    // Cache it
    u8 bpp = (u8)tim->bpp;
    vram_cache_texture(tpage, clut, vram_x, vram_y, tim->width, tim->height, bpp, tex_id);
    
    return tex_id;
}

/* Cache an externally-created texture ID in the VRAM lookup table */
void gpu_vram_cache_texture_id(u32 tex_id, u16 tpage, u16 clut) {
    if (g_gfx.vram_texture_count >= MAX_VRAM_TEXTURES) {
        CR_LOG(CR_LOG_WARN, "VRAM texture cache full, cannot cache TPAGE=0x%04X CLUT=0x%04X", tpage, clut);
        return;
    }
    VramTextureEntry* entry = &g_gfx.vram_textures[g_gfx.vram_texture_count++];
    entry->tex_id = (GLuint)tex_id;
    entry->tpage = tpage;
    entry->clut = clut;
    entry->x = 0; entry->y = 0;
    entry->w = 0; entry->h = 0;
    entry->bpp = 32;
    entry->valid = true;
    CR_LOG(CR_LOG_INFO, "VRAM cache: TPAGE=0x%04X CLUT=0x%04X -> tex=%u (cached)", tpage, clut, tex_id);
}

/* Lookup texture by TPAGE and CLUT (used during primitive rendering) */
GLuint gpu_vram_lookup_texture(u16 tpage, u16 clut) {
    GLuint tex = vram_find_texture(tpage, clut);
    if (tex) return tex;
    // Fallback to white texture
    return g_gfx.white_tex;
}

/* Clear VRAM cache */
void gpu_vram_clear_cache(void) {
    for (u32 i = 0; i < g_gfx.vram_texture_count; i++) {
        if (g_gfx.vram_textures[i].valid && g_gfx.vram_textures[i].tex_id) {
            glDeleteTextures(1, &g_gfx.vram_textures[i].tex_id);
        }
    }
    g_gfx.vram_texture_count = 0;
    memset(g_gfx.vram_textures, 0, sizeof(g_gfx.vram_textures));
    CR_LOG(CR_LOG_INFO, "VRAM cache cleared");
}

/* GP1 command handler (PS1 GPU control port) */
void gpu_gp1_command(u32 cmd) {
    u8 cmd_id = (cmd >> 24) & 0xFF;

    switch (cmd_id) {
    case 0x00: /* Reset GPU */
        CR_LOG(CR_LOG_INFO, "GP1: Reset GPU");
        gpu_vram_clear_cache();
        break;
    case 0x01: /* Reset command buffer */
        CR_LOG(CR_LOG_DEBUG, "GP1: Reset command buffer");
        break;
    case 0x02: /* Acknowledge GPU interrupt */
        CR_LOG(CR_LOG_DEBUG, "GP1: Acknowledge interrupt");
        break;
    case 0x03: /* Display enable (1=on, 0=off) */
        CR_LOG(CR_LOG_DEBUG, "GP1: Display %s", (cmd & 0x1) ? "ON" : "OFF");
        break;
    case 0x04: /* DMA direction setup */
        CR_LOG(CR_LOG_DEBUG, "GP1: DMA direction = %u", cmd & 0x3);
        break;
    case 0x05: /* Start of display area in VRAM */
        CR_LOG(CR_LOG_DEBUG, "GP1: Display area X=%u Y=%u", cmd & 0x3FF, (cmd >> 10) & 0x1FF);
        break;
    case 0x06: /* Horizontal display range */
        CR_LOG(CR_LOG_DEBUG, "GP1: H display range %u-%u", cmd & 0x7FF, (cmd >> 12) & 0x7FF);
        break;
    case 0x07: /* Vertical display range */
        CR_LOG(CR_LOG_DEBUG, "GP1: V display range %u-%u", cmd & 0x3FF, (cmd >> 10) & 0x3FF);
        break;
    case 0x08: /* Display mode */
        CR_LOG(CR_LOG_DEBUG, "GP1: Display mode 0x%08X", cmd);
        break;
    default:
        CR_LOG(CR_LOG_DEBUG, "GP1: Unknown command 0x%02X (0x%08X)", cmd_id, cmd);
        break;
    }
}