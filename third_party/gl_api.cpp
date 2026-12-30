// Runtime loader for the OpenGL 1.2+ entry points used by Encombat (GL 3.3 core shaders,
// VBOs, VAOs, mipmaps). On Windows opengl32.dll only exports GL 1.1, so everything above
// that is fetched with wglGetProcAddress() once the WGL context is current. On other
// platforms this translation unit is empty (libGL / gl_stub.cpp supply the symbols).
#include "GL/gl_api.h"

#if defined(_WIN32)

#include <cstdio>

namespace {
void* g_missing = nullptr;

void* glp(const char* name) {
    void* p = nullptr;
    // wglGetProcAddress returns function pointers in the driver-internal range; some
    // drivers return a small sentinel (1, 2, 3, -1) for symbols they do not have.
    p = (void*)wglGetProcAddress(name);
    if (p == nullptr || p == (void*)0x1 || p == (void*)0x2 || p == (void*)0x3 || p == (void*)-1) {
        HMODULE mod = GetModuleHandleA("opengl32.dll");
        if (mod) p = (void*)GetProcAddress(mod, name);
    }
    if (p == nullptr) {
        if (!g_missing) g_missing = const_cast<char*>(name);
        std::fprintf(stderr, "[gl] missing entry point: %s\n", name);
    }
    return p;
}
} // namespace

PFNGLGENERATEMIPMAPPROC glGenerateMipmap = nullptr;
PFNGLACTIVETEXTUREPROC glActiveTexture = nullptr;
PFNGLGENBUFFERSPROC glGenBuffers = nullptr;
PFNGLDELETEBUFFERSPROC glDeleteBuffers = nullptr;
PFNGLBINDBUFFERPROC glBindBuffer = nullptr;
PFNGLBUFFERDATAPROC glBufferData = nullptr;
PFNGLGENVERTEXARRAYSPROC glGenVertexArrays = nullptr;
PFNGLBINDVERTEXARRAYPROC glBindVertexArray = nullptr;
PFNGLDELETEVERTEXARRAYSPROC glDeleteVertexArrays = nullptr;
PFNGLENABLEVERTEXATTRIBARRAYPROC glEnableVertexAttribArray = nullptr;
PFNGLDISABLEVERTEXATTRIBARRAYPROC glDisableVertexAttribArray = nullptr;
PFNGLVERTEXATTRIBPOINTERPROC glVertexAttribPointer = nullptr;
PFNGLCREATESHADERPROC glCreateShader = nullptr;
PFNGLSHADERSOURCEPROC glShaderSource = nullptr;
PFNGLCOMPILESHADERPROC glCompileShader = nullptr;
PFNGLGETSHADERIVPROC glGetShaderiv = nullptr;
PFNGLGETSHADERINFOLOGPROC glGetShaderInfoLog = nullptr;
PFNGLCREATEPROGRAMPROC glCreateProgram = nullptr;
PFNGLATTACHSHADERPROC glAttachShader = nullptr;
PFNGLLINKPROGRAMPROC glLinkProgram = nullptr;
PFNGLGETPROGRAMIVPROC glGetProgramiv = nullptr;
PFNGLGETPROGRAMINFOLOGPROC glGetProgramInfoLog = nullptr;
PFNGLDELETESHADERPROC glDeleteShader = nullptr;
PFNGLDELETEPROGRAMPROC glDeleteProgram = nullptr;
PFNGLUSEPROGRAMPROC glUseProgram = nullptr;
PFNGLGETUNIFORMLOCATIONPROC glGetUniformLocation = nullptr;
PFNGLUNIFORMMATRIX4FVPROC glUniformMatrix4fv = nullptr;
PFNGLUNIFORM1IPROC glUniform1i = nullptr;
PFNGLUNIFORM1FPROC glUniform1f = nullptr;
PFNGLUNIFORM2FPROC glUniform2f = nullptr;
PFNGLUNIFORM3FPROC glUniform3f = nullptr;
PFNGLUNIFORM4FPROC glUniform4f = nullptr;

bool glApiLoad() {
    g_missing = nullptr;
    glGenerateMipmap = (PFNGLGENERATEMIPMAPPROC)glp("glGenerateMipmap");
    glActiveTexture = (PFNGLACTIVETEXTUREPROC)glp("glActiveTexture");
    glGenBuffers = (PFNGLGENBUFFERSPROC)glp("glGenBuffers");
    glDeleteBuffers = (PFNGLDELETEBUFFERSPROC)glp("glDeleteBuffers");
    glBindBuffer = (PFNGLBINDBUFFERPROC)glp("glBindBuffer");
    glBufferData = (PFNGLBUFFERDATAPROC)glp("glBufferData");
    glGenVertexArrays = (PFNGLGENVERTEXARRAYSPROC)glp("glGenVertexArrays");
    glBindVertexArray = (PFNGLBINDVERTEXARRAYPROC)glp("glBindVertexArray");
    glDeleteVertexArrays = (PFNGLDELETEVERTEXARRAYSPROC)glp("glDeleteVertexArrays");
    glEnableVertexAttribArray = (PFNGLENABLEVERTEXATTRIBARRAYPROC)glp("glEnableVertexAttribArray");
    glDisableVertexAttribArray = (PFNGLDISABLEVERTEXATTRIBARRAYPROC)glp("glDisableVertexAttribArray");
    glVertexAttribPointer = (PFNGLVERTEXATTRIBPOINTERPROC)glp("glVertexAttribPointer");
    glCreateShader = (PFNGLCREATESHADERPROC)glp("glCreateShader");
    glShaderSource = (PFNGLSHADERSOURCEPROC)glp("glShaderSource");
    glCompileShader = (PFNGLCOMPILESHADERPROC)glp("glCompileShader");
    glGetShaderiv = (PFNGLGETSHADERIVPROC)glp("glGetShaderiv");
    glGetShaderInfoLog = (PFNGLGETSHADERINFOLOGPROC)glp("glGetShaderInfoLog");
    glCreateProgram = (PFNGLCREATEPROGRAMPROC)glp("glCreateProgram");
    glAttachShader = (PFNGLATTACHSHADERPROC)glp("glAttachShader");
    glLinkProgram = (PFNGLLINKPROGRAMPROC)glp("glLinkProgram");
    glGetProgramiv = (PFNGLGETPROGRAMIVPROC)glp("glGetProgramiv");
    glGetProgramInfoLog = (PFNGLGETPROGRAMINFOLOGPROC)glp("glGetProgramInfoLog");
    glDeleteShader = (PFNGLDELETESHADERPROC)glp("glDeleteShader");
    glDeleteProgram = (PFNGLDELETEPROGRAMPROC)glp("glDeleteProgram");
    glUseProgram = (PFNGLUSEPROGRAMPROC)glp("glUseProgram");
    glGetUniformLocation = (PFNGLGETUNIFORMLOCATIONPROC)glp("glGetUniformLocation");
    glUniformMatrix4fv = (PFNGLUNIFORMMATRIX4FVPROC)glp("glUniformMatrix4fv");
    glUniform1i = (PFNGLUNIFORM1IPROC)glp("glUniform1i");
    glUniform1f = (PFNGLUNIFORM1FPROC)glp("glUniform1f");
    glUniform2f = (PFNGLUNIFORM2FPROC)glp("glUniform2f");
    glUniform3f = (PFNGLUNIFORM3FPROC)glp("glUniform3f");
    glUniform4f = (PFNGLUNIFORM4FPROC)glp("glUniform4f");
    return g_missing == nullptr;
}

#endif  // _WIN32
