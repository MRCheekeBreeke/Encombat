// Runtime loader for the OpenGL 1.2+ entry points used by Encombat (GL 3.3 core shaders,
// VBOs, VAOs, mipmaps). On Windows opengl32.dll only exports GL 1.1, so everything above
// that is fetched with wglGetProcAddress() once the WGL context is current. On other
// platforms this translation unit is empty (libGL / gl_stub.cpp supply the symbols).
#include "GL/gl_api.h"

#if defined(_WIN32)

#include <cstdio>
#include <cstring>

namespace {
int g_missingCount = 0;
char g_firstMissing[64] = {};

void* glp(const char* name) {
    void* p = nullptr;
    // wglGetProcAddress returns function pointers in the driver-internal range; some
    // drivers return a small sentinel (1, 2, 3, -1) for symbols they do not have.
    p = (void*)wglGetProcAddress(name);
    if (p == nullptr || p == (void*)0x1 || p == (void*)0x2 || p == (void*)0x3 || p == (void*)-1) {
        p = nullptr;
        HMODULE mod = GetModuleHandleA("opengl32.dll");
        if (mod) p = (void*)GetProcAddress(mod, name);
    }
    if (p == nullptr) {
        g_missingCount++;
        if (g_firstMissing[0] == 0) {
            std::strncpy(g_firstMissing, name, sizeof(g_firstMissing) - 1);
            g_firstMissing[sizeof(g_firstMissing) - 1] = 0;
        }
    }
    return p;
}

struct Entry { const char* name; void** slot; };
// Every pointer is stored through this table so glApiLoad(), glApiReady() and glApiHave()
// can never drift out of sync with the variables.
#define GLENTRY(n) { #n, (void**)&n }
const Entry* entryTable(int& count) {
    static const Entry table[] = {
        GLENTRY(glGenerateMipmap), GLENTRY(glActiveTexture),
        GLENTRY(glGenBuffers), GLENTRY(glDeleteBuffers), GLENTRY(glBindBuffer), GLENTRY(glBufferData),
        GLENTRY(glGenVertexArrays), GLENTRY(glBindVertexArray), GLENTRY(glDeleteVertexArrays),
        GLENTRY(glEnableVertexAttribArray), GLENTRY(glDisableVertexAttribArray), GLENTRY(glVertexAttribPointer),
        GLENTRY(glCreateShader), GLENTRY(glShaderSource), GLENTRY(glCompileShader), GLENTRY(glGetShaderiv),
        GLENTRY(glGetShaderInfoLog), GLENTRY(glCreateProgram), GLENTRY(glAttachShader), GLENTRY(glLinkProgram),
        GLENTRY(glGetProgramiv), GLENTRY(glGetProgramInfoLog), GLENTRY(glDeleteShader), GLENTRY(glDeleteProgram),
        GLENTRY(glUseProgram), GLENTRY(glGetUniformLocation), GLENTRY(glUniformMatrix4fv), GLENTRY(glUniform1i),
        GLENTRY(glUniform1f), GLENTRY(glUniform2f), GLENTRY(glUniform3f), GLENTRY(glUniform4f),
    };
    count = int(sizeof(table) / sizeof(table[0]));
    return table;
}
#undef GLENTRY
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
    g_missingCount = 0;
    g_firstMissing[0] = 0;
    int count = 0;
    const Entry* table = entryTable(count);
    for (int i = 0; i < count; ++i) *table[i].slot = glp(table[i].name);
    if (g_missingCount > 0) {
        std::fprintf(stderr, "[gl] %d entry point(s) unavailable, first: %s\n", g_missingCount, g_firstMissing);
    }
    return g_missingCount == 0;
}

bool glApiHave(const char* name) {
    if (!name) return false;
    int count = 0;
    const Entry* table = entryTable(count);
    for (int i = 0; i < count; ++i)
        if (std::strcmp(table[i].name, name) == 0) return *table[i].slot != nullptr;
    return false;
}

bool glApiReady(const char* const* names, int count) {
    for (int i = 0; i < count; ++i)
        if (!glApiHave(names[i])) return false;
    return true;
}

void glApiBindContext() {}

#endif  // _WIN32
