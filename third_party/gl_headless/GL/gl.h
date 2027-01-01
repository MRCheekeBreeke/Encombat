#pragma once
#ifndef ENCOMBAT_GL_STUB
#define ENCOMBAT_GL_STUB
// Build-time OpenGL 3.3 prototype header for Linux hosts without libGL-dev.
// The real game links against system opengl32.lib / libGL on Win10 & desktop Linux.
#include <stddef.h>
typedef unsigned int GLenum; typedef unsigned char GLboolean; typedef unsigned int GLbitfield;
typedef void GLvoid; typedef signed char GLbyte; typedef short GLshort; typedef int GLint;
typedef unsigned char GLubyte; typedef unsigned short GLushort; typedef unsigned int GLuint;
typedef float GLfloat; typedef double GLdouble; typedef char GLchar; typedef ptrdiff_t GLsizeiptr;
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_NO_ERROR 0
#define GL_DEPTH_TEST 0x0B71
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_BACK 0x0405
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_TRIANGLES 0x0004
#define GL_LINES 0x0001
#define GL_LINE_WIDTH 0x0B21
#define GL_VERSION 0x1F02
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_ARRAY_BUFFER 0x8892
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_FLOAT 0x1406
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_REPEAT 0x2901
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_ALPHA 0x1906
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TEXTURE_COMPONENTS 0x0D56
#define GL_GENERATE_MIPMAP 0x8191
#define GL_UNSIGNED_INT 0x1405
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER 0x8D40
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RENDERBUFFER 0x8D41
#define GL_DEPTH_COMPONENT 0x1902
#define GL_RGB 0x1907
#define GL_PROJECTION 0x1701
#define GL_MODELVIEW 0x1700
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_NEAREST 0x2600
extern "C" {
void glEnable(GLenum); void glDisable(GLenum); void glCullFace(GLenum);
void glBlendFunc(GLenum, GLenum); void glClearColor(float,float,float,float);
void glClear(GLbitfield); void glViewport(int,int,int,int); void glLineWidth(float);
void glGenVertexArrays(int, GLuint*); void glBindVertexArray(GLuint); void glDeleteVertexArrays(int, const GLuint*);
void glGenBuffers(int, GLuint*); void glBindBuffer(GLenum, GLuint);
void glBufferData(GLenum, GLsizeiptr, const void*, GLenum);
void glEnableVertexAttribArray(GLuint); void glDisableVertexAttribArray(GLuint);
void glVertexAttribPointer(GLuint, int, GLenum, GLboolean, int, const void*);
void glDrawArrays(GLenum, int, int); void glDrawElements(GLenum, int, GLenum, const void*);
void glUseProgram(GLuint);
GLuint glCreateShader(GLenum); void glShaderSource(GLuint, int, const GLchar* const*, const int*);
void glCompileShader(GLuint); void glGetShaderiv(GLuint, GLenum, GLint*);
void glGetShaderInfoLog(GLuint, int, int*, GLchar*);
GLuint glCreateProgram(); void glAttachShader(GLuint, GLuint); void glLinkProgram(GLuint);
void glGetProgramiv(GLuint, GLenum, GLint*); void glGetProgramInfoLog(GLuint, int, int*, GLchar*);
void glDeleteShader(GLuint); void glDeleteProgram(GLuint); void glDeleteBuffers(int, const GLuint*);
GLint glGetUniformLocation(GLuint, const GLchar*);
void glUniformMatrix4fv(GLint, int, GLboolean, const float*);
void glUniform4f(GLint,float,float,float,float); void glUniform3f(GLint,float,float,float);
void glUniform2f(GLint,float,float); void glUniform1i(GLint,GLint); void glUniform1f(GLint,float);
void glActiveTexture(GLenum);
void glGenTextures(int, GLuint*); void glDeleteTextures(int, const GLuint*);
void glBindTexture(GLenum, GLuint); void glTexParameteri(GLenum,GLenum,GLint);
void glPixelStorei(GLenum,GLint);
void glTexImage2D(GLenum,GLint,GLint,int,int,GLint,GLenum,GLenum,const void*);
void glGenerateMipmap(GLenum); void glReadPixels(int,int,int,int,GLenum,GLenum,void*);
void glDepthMask(GLboolean); void glDepthRange(double,double); void glClearDepth(double);
const GLubyte* glGetString(GLenum);
}
#endif
