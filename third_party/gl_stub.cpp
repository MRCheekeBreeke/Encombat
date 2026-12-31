// No-op OpenGL symbol stubs for headless test builds on hosts without libGL.
// On Win10 / desktop Linux the real opengl32.lib / libGL is linked instead
// (on Windows GL 3.3 entry points are resolved at runtime by third_party/gl_api.cpp).
#include "GL/gl.h"

extern "C" {
void glDepthMask(GLboolean) {}
void glDepthRange(double,double) {}
void glClearDepth(double) {}
void glEnable(GLenum) {}
void glDisable(GLenum) {}
void glCullFace(GLenum) {}
void glBlendFunc(GLenum, GLenum) {}
void glClearColor(float,float,float,float) {}
void glClear(GLbitfield) {}
void glViewport(int,int,int,int) {}
void glLineWidth(float) {}
void glGenVertexArrays(int n, GLuint* a) { for (int i=0;i<n;++i) a[i]=1; }
void glBindVertexArray(GLuint) {}
void glDeleteVertexArrays(int, const GLuint*) {}
void glGenBuffers(int n, GLuint* a) { for (int i=0;i<n;++i) a[i]=1; }
void glBindBuffer(GLenum, GLuint) {}
void glBufferData(GLenum, GLsizeiptr, const void*, GLenum) {}
void glEnableVertexAttribArray(GLuint) {}
void glDisableVertexAttribArray(GLuint) {}
void glVertexAttribPointer(GLuint,int,GLenum,GLboolean,int,const void*) {}
void glDrawArrays(GLenum,int,int) {}
void glDrawElements(GLenum,int,GLenum,const void*) {}
void glUseProgram(GLuint) {}
GLuint glCreateShader(GLenum) { return 1; }
void glShaderSource(GLuint,int,const GLchar* const*,const int*) {}
void glCompileShader(GLuint) {}
void glGetShaderiv(GLuint,GLenum,GLint* p) { if (p) *p = GL_TRUE; }
void glGetShaderInfoLog(GLuint,int,int*,GLchar*) {}
GLuint glCreateProgram() { return 1; }
void glAttachShader(GLuint,GLuint) {}
void glLinkProgram(GLuint) {}
void glGetProgramiv(GLuint,GLenum,GLint* p) { if (p) *p = GL_TRUE; }
void glGetProgramInfoLog(GLuint,int,int*,GLchar*) {}
void glDeleteShader(GLuint) {}
void glDeleteProgram(GLuint) {}
void glDeleteBuffers(int,const GLuint*) {}
GLint glGetUniformLocation(GLuint,const GLchar*) { return 0; }
void glUniformMatrix4fv(GLint,int,GLboolean,const float*) {}
void glUniform4f(GLint,float,float,float,float) {}
void glUniform3f(GLint,float,float,float) {}
void glUniform2f(GLint,float,float) {}
void glUniform1i(GLint,GLint) {}
void glUniform1f(GLint,float) {}
void glActiveTexture(GLenum) {}
void glGenTextures(int n, GLuint* a) { for (int i=0;i<n;++i) a[i]=1; }
void glDeleteTextures(int,const GLuint*) {}
void glBindTexture(GLenum,GLuint) {}
void glTexParameteri(GLenum,GLenum,GLint) {}
void glPixelStorei(GLenum,GLint) {}
void glTexImage2D(GLenum,GLint,GLint,int,int,GLint,GLenum,GLenum,const void*) {}
void glGenerateMipmap(GLenum) {}
void glReadPixels(int,int,int,int,GLenum,GLenum,void*) {}
const GLubyte* glGetString(GLenum) { return (const GLubyte*)"3.3.0 (headless test stub)"; }
}
