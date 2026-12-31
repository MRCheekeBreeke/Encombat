#pragma once
// Thin GL 3.3-core entry point layer.
//
// On Windows opengl32.dll only exports OpenGL 1.1; everything from 1.2 upward must be
// resolved at runtime with wglGetProcAddress() once a context is current. On Linux the
// symbols are simply declared (libGL exports them; headless test builds satisfy them with
// third_party/gl_stub.cpp). This header provides declarations that work with the real
// system <GL/gl.h> on mingw-w64 and with third_party/GL/gl.h on hosts without libGL-dev.
//
// Every call site includes this instead of <GL/gl.h> directly.

#if defined(_WIN32)
  #include <windows.h>
  #include <GL/gl.h>            // real mingw-w64 header: GL 1.1 types + WINGDIAPI/APIENTRY macros
#else
  #include <GL/gl.h>            // system header or the vendored prototype header (third_party/GL)
#endif

#if defined(_WIN32)
  #include <cstddef>
  typedef char GLchar;
  typedef ptrdiff_t GLsizeiptr;
  typedef ptrdiff_t GLintptr;
#endif

#ifndef APIENTRY
  #define APIENTRY
#endif
#ifndef GLAPI
  #define GLAPI extern
#endif
#ifndef GLAPIENTRY
  #define GLAPIENTRY APIENTRY
#endif

// ---------------------------------------------------------------- constants
#ifndef GL_ARRAY_BUFFER
  #define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
  #define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_DYNAMIC_DRAW
  #define GL_DYNAMIC_DRAW 0x88E8
#endif
#ifndef GL_STATIC_DRAW
  #define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_TEXTURE0
  #define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_ZERO
  #define GL_ZERO 0
#endif
#ifndef GL_ONE
  #define GL_ONE 1
#endif
#ifndef GL_SRC_COLOR
  #define GL_SRC_COLOR 0x0300
#endif
#ifndef GL_ONE_MINUS_SRC_COLOR
  #define GL_ONE_MINUS_SRC_COLOR 0x0301
#endif
#ifndef GL_DST_COLOR
  #define GL_DST_COLOR 0x0306
#endif
#ifndef GL_ONE_MINUS_DST_COLOR
  #define GL_ONE_MINUS_DST_COLOR 0x0307
#endif
#ifndef GL_VERTEX_SHADER
  #define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_FRAGMENT_SHADER
  #define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_COMPILE_STATUS
  #define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
  #define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_CLAMP_TO_EDGE
  #define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_RGBA8
  #define GL_RGBA8 0x8058
#endif
#ifndef GL_FRAMEBUFFER
  #define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
  #define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_RENDERBUFFER
  #define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_COLOR_ATTACHMENT0
  #define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_COMPONENT
  #define GL_DEPTH_COMPONENT 0x1902
#endif
#ifndef GL_NUM_EXTENSIONS
  #define GL_NUM_EXTENSIONS 0x821D
#endif
#ifndef GL_GENERATE_MIPMAP
  #define GL_GENERATE_MIPMAP 0x8191
#endif
#ifndef GL_FALSE
  #define GL_FALSE 0
#endif
#ifndef GL_TRUE
  #define GL_TRUE 1
#endif

// ---------------------------------------------------------------- function pointers
//
// Naming: the public name (glCreateShader, glBindVertexArray, ...) is used at call sites.
// On Windows it is a function pointer resolved by glApiLoad(); on every other platform it
// is a plain extern declaration implemented by libGL (desktop) or gl_stub.cpp (tests).

#if defined(_WIN32)

// GL 1.1 symbols (glEnable, glTexImage2D, glGetString, ...) are exported directly by
// opengl32.dll and declared by the real <GL/gl.h>. Only the 1.2+ entry points below need
// runtime resolution.
typedef void (__stdcall *PFNGLGENERATEMIPMAPPROC)(GLenum);
typedef void (__stdcall *PFNGLACTIVETEXTUREPROC)(GLenum);
typedef void (__stdcall *PFNGLGENBUFFERSPROC)(GLsizei, GLuint*);
typedef void (__stdcall *PFNGLDELETEBUFFERSPROC)(GLsizei, const GLuint*);
typedef void (__stdcall *PFNGLBINDBUFFERPROC)(GLenum, GLuint);
typedef void (__stdcall *PFNGLBUFFERDATAPROC)(GLenum, GLsizeiptr, const void*, GLenum);
typedef void (__stdcall *PFNGLGENVERTEXARRAYSPROC)(GLsizei, GLuint*);
typedef void (__stdcall *PFNGLBINDVERTEXARRAYPROC)(GLuint);
typedef void (__stdcall *PFNGLDELETEVERTEXARRAYSPROC)(GLsizei, const GLuint*);
typedef void (__stdcall *PFNGLENABLEVERTEXATTRIBARRAYPROC)(GLuint);
typedef void (__stdcall *PFNGLDISABLEVERTEXATTRIBARRAYPROC)(GLuint);
typedef void (__stdcall *PFNGLVERTEXATTRIBPOINTERPROC)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
typedef GLuint (__stdcall *PFNGLCREATESHADERPROC)(GLenum);
typedef void (__stdcall *PFNGLSHADERSOURCEPROC)(GLuint, GLsizei, const GLchar* const*, const GLint*);
typedef void (__stdcall *PFNGLCOMPILESHADERPROC)(GLuint);
typedef void (__stdcall *PFNGLGETSHADERIVPROC)(GLuint, GLenum, GLint*);
typedef void (__stdcall *PFNGLGETSHADERINFOLOGPROC)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef GLuint (__stdcall *PFNGLCREATEPROGRAMPROC)();
typedef void (__stdcall *PFNGLATTACHSHADERPROC)(GLuint, GLuint);
typedef void (__stdcall *PFNGLLINKPROGRAMPROC)(GLuint);
typedef void (__stdcall *PFNGLGETPROGRAMIVPROC)(GLuint, GLenum, GLint*);
typedef void (__stdcall *PFNGLGETPROGRAMINFOLOGPROC)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef void (__stdcall *PFNGLDELETESHADERPROC)(GLuint);
typedef void (__stdcall *PFNGLDELETEPROGRAMPROC)(GLuint);
typedef void (__stdcall *PFNGLUSEPROGRAMPROC)(GLuint);
typedef GLint (__stdcall *PFNGLGETUNIFORMLOCATIONPROC)(GLuint, const GLchar*);
typedef void (__stdcall *PFNGLUNIFORMMATRIX4FVPROC)(GLint, GLsizei, GLboolean, const GLfloat*);
typedef void (__stdcall *PFNGLUNIFORM1IPROC)(GLint, GLint);
typedef void (__stdcall *PFNGLUNIFORM1FPROC)(GLint, GLfloat);
typedef void (__stdcall *PFNGLUNIFORM2FPROC)(GLint, GLfloat, GLfloat);
typedef void (__stdcall *PFNGLUNIFORM3FPROC)(GLint, GLfloat, GLfloat, GLfloat);
typedef void (__stdcall *PFNGLUNIFORM4FPROC)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);

extern PFNGLGENERATEMIPMAPPROC glGenerateMipmap;
extern PFNGLACTIVETEXTUREPROC glActiveTexture;
extern PFNGLGENBUFFERSPROC glGenBuffers;
extern PFNGLDELETEBUFFERSPROC glDeleteBuffers;
extern PFNGLBINDBUFFERPROC glBindBuffer;
extern PFNGLBUFFERDATAPROC glBufferData;
extern PFNGLGENVERTEXARRAYSPROC glGenVertexArrays;
extern PFNGLBINDVERTEXARRAYPROC glBindVertexArray;
extern PFNGLDELETEVERTEXARRAYSPROC glDeleteVertexArrays;
extern PFNGLENABLEVERTEXATTRIBARRAYPROC glEnableVertexAttribArray;
extern PFNGLDISABLEVERTEXATTRIBARRAYPROC glDisableVertexAttribArray;
extern PFNGLVERTEXATTRIBPOINTERPROC glVertexAttribPointer;
extern PFNGLCREATESHADERPROC glCreateShader;
extern PFNGLSHADERSOURCEPROC glShaderSource;
extern PFNGLCOMPILESHADERPROC glCompileShader;
extern PFNGLGETSHADERIVPROC glGetShaderiv;
extern PFNGLGETSHADERINFOLOGPROC glGetShaderInfoLog;
extern PFNGLCREATEPROGRAMPROC glCreateProgram;
extern PFNGLATTACHSHADERPROC glAttachShader;
extern PFNGLLINKPROGRAMPROC glLinkProgram;
extern PFNGLGETPROGRAMIVPROC glGetProgramiv;
extern PFNGLGETPROGRAMINFOLOGPROC glGetProgramInfoLog;
extern PFNGLDELETESHADERPROC glDeleteShader;
extern PFNGLDELETEPROGRAMPROC glDeleteProgram;
extern PFNGLUSEPROGRAMPROC glUseProgram;
extern PFNGLGETUNIFORMLOCATIONPROC glGetUniformLocation;
extern PFNGLUNIFORMMATRIX4FVPROC glUniformMatrix4fv;
extern PFNGLUNIFORM1IPROC glUniform1i;
extern PFNGLUNIFORM1FPROC glUniform1f;
extern PFNGLUNIFORM2FPROC glUniform2f;
extern PFNGLUNIFORM3FPROC glUniform3f;
extern PFNGLUNIFORM4FPROC glUniform4f;

// Resolves every entry point above. Requires a current WGL context.
// Returns false (and logs the first missing symbol) if the driver is older than GL 1.5/2.0.
bool glApiLoad();
// Non-null entry points only. A modern driver plus the Microsoft GDI Generic fallback
// leaves some 3.3 symbols missing; the renderer probes this before touching them so a
// missing function never turns into a jump to address 0 (the old "--gl closes at once").
bool glApiReady(const char* const* names, int count);
bool glApiHave(const char* name);
void glApiBindContext();

#else  // !_WIN32

// libGL (desktop Linux) or third_party/gl_stub.cpp (headless tests) provide the symbols;
// the prototypes come from the included <GL/gl.h>. Nothing to resolve at runtime.
inline bool glApiLoad() { return true; }

#endif
