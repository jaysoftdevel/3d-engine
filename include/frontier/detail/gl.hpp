#pragma once
#include <cstddef>
#include <functional>

namespace vl {
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;
using GLsync = struct SyncObject *;
constexpr GLenum GL_COLOR_BUFFER_BIT = 0x4000, GL_TRIANGLES = 4, GL_FLOAT = 0x1406, GL_UNSIGNED_BYTE = 0x1401,
                 GL_ARRAY_BUFFER = 0x8892, GL_STREAM_DRAW = 0x88E0, GL_VERTEX_SHADER = 0x8B31,
                 GL_FRAGMENT_SHADER = 0x8B30, GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82,
                 GL_TEXTURE_2D = 0x0DE1, GL_TEXTURE0 = 0x84C0, GL_RGBA = 0x1908, GL_RGBA8 = 0x8058,
                 GL_RGBA16F = 0x881A, GL_R11F_G11F_B10F = 0x8C3A, GL_LINEAR = 0x2601,
                 GL_CLAMP_TO_EDGE = 0x812F, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800,
                 GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803, GL_FRAMEBUFFER = 0x8D40,
                 GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_BLEND = 0x0BE2,
                 GL_ONE = 1, GL_SRC_ALPHA = 0x0302, GL_ONE_MINUS_SRC_ALPHA = 0x0303, GL_VERSION = 0x1F02,
                 GL_RENDERER = 0x1F01, GL_NO_ERROR = 0, GL_SCISSOR_TEST = 0x0C11;
#define VL_GL_FUNCTIONS(X)                                                                                           \
    X(void, DisableVertexAttribArray, (GLuint))                                                                     \
    X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                                \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                                              \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei))                                                               \
    X(void, ClearColor, (float, float, float, float))                                                                \
    X(void, Clear, (GLenum)) X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(                                 \
        void, BlendFunc, (GLenum, GLenum)) X(const unsigned char *, GetString, (GLenum)) X(GLenum, GetError,         \
                                                                                           ())                       \
        X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, BindVertexArray, (GLuint)) X(                          \
            void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, GenBuffers, (GLsizei, GLuint *))            \
            X(void, BindBuffer, (GLenum, GLuint)) X(void, DeleteBuffers, (GLsizei, const GLuint *)) X(               \
                void,                                                                                                \
                BufferData,                                                                                          \
                (GLenum, GLsizeiptr, const void *, GLenum)) X(void, EnableVertexAttribArray, (GLuint))               \
                X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(           \
                    GLuint,                                                                                          \
                    CreateShader,                                                                                    \
                    (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *))           \
                    X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint *)) X(              \
                        void,                                                                                        \
                        GetShaderInfoLog,                                                                            \
                        (GLuint, GLsizei, GLsizei *,                                                                 \
                         char *)) X(GLuint, CreateProgram, ()) X(void, AttachShader, (GLuint, GLuint))               \
                        X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint *)) X(           \
                            void,                                                                                    \
                            GetProgramInfoLog,                                                                       \
                            (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint))                    \
                            X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) X(                        \
                                GLint, GetUniformLocation,                                                           \
                                (GLuint,                                                                             \
                                 const char                                                                          \
                                     *)) X(void, Uniform1i,                                                          \
                                           (GLint, GLint)) X(void, Uniform1f, (GLint, float))                        \
                                X(void, Uniform2f, (GLint, float, float)) X(                                         \
                                    void,                                                                            \
                                    Uniform3f,                                                                       \
                                    (GLint, float, float,                                                            \
                                     float)) X(void, Uniform4f, (GLint, float, float, float, float))                 \
                                    X(void, Uniform4fv, (GLint, GLsizei, const float *)) X(                          \
                                        void,                                                                        \
                                        GenTextures,                                                                 \
                                        (GLsizei,                                                                    \
                                         GLuint                                                                      \
                                             *)) X(void, BindTexture,                                                \
                                                   (GLenum, GLuint)) X(void, ActiveTexture, (GLenum))                \
                                        X(void, TexParameteri, (GLenum, GLenum, GLint)) X(                           \
                                            void,                                                                    \
                                            TexImage2D,                                                              \
                                            (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum,          \
                                             const void                                                              \
                                                 *)) X(void, DeleteTextures, (GLsizei, const GLuint *))              \
                                            X(void, GenFramebuffers, (GLsizei, GLuint *)) X(                         \
                                                void,                                                                \
                                                BindFramebuffer,                                                     \
                                                (                                                                    \
                                                    GLenum,                                                          \
                                                    GLuint)) X(void, FramebufferTexture2D,                           \
                                                               (GLenum, GLenum, GLenum, GLuint, GLint))              \
                                                X(GLenum, CheckFramebufferStatus, (GLenum)) X(                       \
                                                    void,                                                            \
                                                    DeleteFramebuffers,                                              \
                                                    (GLsizei,                                                        \
                                                     const GLuint                                                    \
                                                         *)) X(void, DrawArrays, (GLenum, GLint, GLsizei))           \
                                                    X(void, ReadPixels,                                              \
                                                      (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum,               \
                                                       void                                                          \
                                                           *)) X(void, UniformMatrix4fv,                             \
                                                                 (GLint, GLsizei, GLboolean, const float *))         \
                                                        X(void, VertexAttribDivisor, (GLuint, GLuint)) X(            \
                                                            void,                                                    \
                                                            DrawArraysInstanced,                                     \
                                                            (GLenum, GLint, GLsizei,                                 \
                                                             GLsizei)) X(void, PolygonMode,                          \
                                                                         (GLenum, GLenum)) X(void, Finish, ())       \
                                                            X(void, GetIntegerv, (GLenum, GLint *)) X(               \
                                                                void,                                                \
                                                                GetFloatv, (GLenum, float *))                        \
                                                                X(const unsigned char *, GetStringi,                 \
                                                                  (                                                  \
                                                                      GLenum,                                        \
                                                                      GLuint)) X(void, DrawBuffers,                  \
                                                                                 (GLsizei, const GLenum *))          \
                                                                    X(void, DrawBuffer, (GLenum)) X(                 \
                                                                        void,                                        \
                                                                        ReadBuffer,                                  \
                                                                        (                                            \
                                                                            GLenum)) X(void,                         \
                                                                                       GenRenderbuffers,             \
                                                                                       (GLsizei, GLuint *))          \
                                                                        X(void, DeleteRenderbuffers,                 \
                                                                          (GLsizei,                                  \
                                                                           const GLuint                              \
                                                                               *)) X(void, BindRenderbuffer,         \
                                                                                     (GLenum, GLuint))               \
                                                                            X(void,                                  \
                                                                              RenderbufferStorageMultisample,        \
                                                                              (GLenum, GLsizei, GLenum,              \
                                                                               GLsizei, GLsizei))                    \
                                                                                X(void,                              \
                                                                                  FramebufferRenderbuffer,           \
                                                                                  (GLenum, GLenum, GLenum,           \
                                                                                   GLuint))                          \
                                                                                    X(void, BlitFramebuffer,         \
                                                                                      (GLint, GLint, GLint,          \
                                                                                       GLint, GLint, GLint,          \
                                                                                       GLint, GLint, GLenum,         \
                                                                                       GLenum)) X(void,              \
                                                                                                  GenerateMipmap,    \
                                                                                                  (GLenum))          \
                                                                                        X(void,                      \
                                                                                          TexParameterf,             \
                                                                                          (GLenum, GLenum,           \
                                                                                           float))                   \
                                                                                            X(void,                  \
                                                                                              TexParameterfv,        \
                                                                                              (GLenum,               \
                                                                                               GLenum,               \
                                                                                               const float           \
                                                                                                   *))               \
                                                                                                X(void,              \
                                                                                                  PixelStorei,       \
                                                                                                  (GLenum,           \
                                                                                                   GLint))           \
                                                                                                    X(void,          \
                                                                                                      PolygonOffset, \
                                                                                                      (float,        \
                                                                                                       float))
#define JSD_GL_FUNCTIONS(X) \
X(void,CreateBuffers,(GLsizei,GLuint*)) \
X(void,NamedBufferStorage,(GLuint,GLsizeiptr,const void*,GLenum)) \
X(void,NamedBufferData,(GLuint,GLsizeiptr,const void*,GLenum)) \
X(void,GetNamedBufferSubData,(GLuint,GLintptr,GLsizeiptr,void*)) \
X(void,CreateVertexArrays,(GLsizei,GLuint*)) \
X(void,VertexArrayVertexBuffer,(GLuint,GLuint,GLuint,GLintptr,GLsizei)) \
X(void,VertexArrayElementBuffer,(GLuint,GLuint)) \
X(void,VertexArrayAttribFormat,(GLuint,GLuint,GLint,GLenum,GLboolean,GLuint)) \
X(void,VertexArrayAttribBinding,(GLuint,GLuint,GLuint)) \
X(void,EnableVertexArrayAttrib,(GLuint,GLuint)) \
X(void,VertexArrayBindingDivisor,(GLuint,GLuint,GLuint)) \
X(void,DrawElementsInstanced,(GLenum,GLsizei,GLenum,const void*,GLsizei)) \
X(void,BufferSubData,(GLenum,GLintptr,GLsizeiptr,const void*)) \
X(void*,MapBufferRange,(GLenum,GLintptr,GLsizeiptr,GLenum)) \
X(GLboolean,UnmapBuffer,(GLenum)) \
X(void,DepthFunc,(GLenum)) \
X(void,ColorMaski,(GLuint,GLboolean,GLboolean,GLboolean,GLboolean)) \
X(void,TexImage3D,(GLenum,GLint,GLint,GLsizei,GLsizei,GLsizei,GLint,GLenum,GLenum,const void*)) \
X(void,DepthMask,(GLboolean)) \
X(void,ColorMask,(GLboolean,GLboolean,GLboolean,GLboolean)) \
X(void,TexBuffer,(GLenum,GLenum,GLuint)) \
X(void,GenQueries,(GLsizei,GLuint*)) \
X(void,DeleteQueries,(GLsizei,const GLuint*)) \
X(void,BeginQuery,(GLenum,GLuint)) \
X(void,EndQuery,(GLenum)) \
X(void,GetQueryObjectiv,(GLuint,GLenum,GLint*)) \
X(void,GetQueryObjectui64v,(GLuint,GLenum,unsigned long long*)) \
X(void,QueryCounter,(GLuint,GLenum)) \
X(void,CompressedTexImage2D,(GLenum,GLint,GLenum,GLsizei,GLsizei,GLint,GLsizei,const void*)) \
X(void,CompressedTexSubImage2D,(GLenum,GLint,GLint,GLint,GLsizei,GLsizei,GLenum,GLsizei,const void*)) \
X(void,TexSubImage2D,(GLenum,GLint,GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,const void*)) \
X(void,GetTexImage,(GLenum,GLint,GLenum,GLenum,void*)) \
X(void,GetBufferSubData,(GLenum,std::ptrdiff_t,GLsizeiptr,void*)) \
X(GLsync,FenceSync,(GLenum,unsigned)) \
X(GLenum,ClientWaitSync,(GLsync,unsigned,unsigned long long)) \
X(void,DeleteSync,(GLsync)) \
X(void,GenSamplers,(GLsizei,GLuint*)) \
X(void,DeleteSamplers,(GLsizei,const GLuint*)) \
X(void,BindSampler,(GLuint,GLuint)) \
X(void,SamplerParameteri,(GLuint,GLenum,GLint)) \
X(void,SamplerParameterfv,(GLuint,GLenum,const float*))

#define JSD_GL_CORE_FEATURES(X) \
X(void,BlendFuncSeparate,(GLenum,GLenum,GLenum,GLenum)) \
X(void,ProgramParameteri,(GLuint,GLenum,GLint)) \
X(void,GetProgramBinary,(GLuint,GLsizei,GLsizei*,GLenum*,void*)) \
X(void,ProgramBinary,(GLuint,GLenum,const void*,GLsizei)) \
X(void,PatchParameteri,(GLenum,GLint)) \
X(void,BindImageTexture,(GLuint,GLuint,GLint,GLboolean,GLint,GLenum,GLenum)) \
X(void,ImageMemoryBarrier,(unsigned)) \
X(void,DrawArraysInstancedBaseInstance,(GLenum,GLint,GLsizei,GLsizei,GLuint)) \
X(void,DrawElementsInstancedBaseInstance,(GLenum,GLsizei,GLenum,const void*,GLsizei,GLuint)) \
X(void,BlendFunci,(GLuint,GLenum,GLenum)) \
X(void,BlendFuncSeparatei,(GLuint,GLenum,GLenum,GLenum,GLenum)) \
X(void,ClearBufferfv,(GLenum,GLint,const float*)) \
X(void,ClearBufferuiv,(GLenum,GLint,const unsigned*)) \
X(void,FramebufferTextureLayer,(GLenum,GLenum,GLuint,GLint,GLint)) \
X(void,BindBufferBase,(GLenum,GLuint,GLuint)) \
X(void,BindBufferRange,(GLenum,GLuint,GLuint,GLintptr,GLsizeiptr)) \
X(void,VertexAttribIPointer,(GLuint,GLint,GLenum,GLsizei,const void*)) \
X(void,GetIntegeri_v,(GLenum,GLuint,GLint*)) \
X(void,Uniform1ui,(GLint,unsigned)) \
X(void,DispatchCompute,(GLuint,GLuint,GLuint)) \
X(void,ClearBufferData,(GLenum,GLenum,GLenum,GLenum,const void*)) \
X(void,DrawArraysIndirect,(GLenum,const void*)) \
X(void,DrawElementsIndirect,(GLenum,GLenum,const void*)) \
X(void,MultiDrawElementsIndirect,(GLenum,GLenum,const void*,GLsizei,GLsizei))

struct GL {
#define VL_DECLARE(result, name, args) result(*name) args = nullptr;
    VL_GL_FUNCTIONS(VL_DECLARE)
    JSD_GL_FUNCTIONS(VL_DECLARE)
    JSD_GL_CORE_FEATURES(VL_DECLARE)
#undef VL_DECLARE
    // Bindless textures are an extension of the core API.
    unsigned long long (*GetTextureHandle)(GLuint) = nullptr;
    void (*MakeTextureHandleResident)(unsigned long long) = nullptr;
    void (*MakeTextureHandleNonResident)(unsigned long long) = nullptr;
    void (*UniformHandleui64)(GLint,unsigned long long) = nullptr;
    void load(const std::function<void *(const char *)> &resolve);
};
} // namespace vl


