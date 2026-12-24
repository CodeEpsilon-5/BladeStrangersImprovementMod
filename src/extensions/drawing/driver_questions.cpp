#include "driver_questions.h"

#include <windows.h>

#include <GL/gl.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>

#include "addresses.h"
#include "driver_answers.h"
#include "iat.h"
#include "log.h"

// Everything here runs on the thread that draws, which is the only one that uses OpenGL.

namespace bsr {
namespace {

constexpr GLenum kMaxAnisotropy = 0x84FF;
constexpr GLenum kFramebuffer = 0x8D40;
constexpr GLenum kDrawFramebuffer = 0x8CA9;
constexpr GLenum kFramebufferComplete = 0x8CD5;

using LocationFn = GLint(WINAPI*)(GLuint program, const char* name);
using ProgramFn = void(WINAPI*)(GLuint program);
using CheckFramebufferFn = GLenum(WINAPI*)(GLenum target);
using BindFramebufferFn = void(WINAPI*)(GLenum target, GLuint framebuffer);
using AttachTextureFn = void(WINAPI*)(GLenum target, GLenum attachment, GLenum kind, GLuint texture, GLint level);
using AttachBufferFn = void(WINAPI*)(GLenum target, GLenum attachment, GLenum kind, GLuint buffer);
using DeleteFramebuffersFn = void(WINAPI*)(GLsizei count, const GLuint* framebuffers);

decltype(&wglGetProcAddress) g_real_get_address = nullptr;
decltype(&glGetFloatv) g_real_get_float = nullptr;
decltype(&glGetError) g_real_get_error = nullptr;
decltype(&glDeleteTextures) g_real_delete_textures = nullptr;
LocationFn g_real_attribute = nullptr;
LocationFn g_real_uniform = nullptr;
ProgramFn g_real_link = nullptr;
ProgramFn g_real_delete_program = nullptr;
CheckFramebufferFn g_real_check_framebuffer = nullptr;
BindFramebufferFn g_real_bind_framebuffer = nullptr;
AttachTextureFn g_real_attach_texture = nullptr;
AttachBufferFn g_real_attach_buffer = nullptr;
DeleteFramebuffersFn g_real_delete_framebuffers = nullptr;

bool g_remember = true;
bool g_skip_errors = false;

// The answers of one OpenGL context. The numbers of its objects mean something else in another one,
// and the game can get a new one, for example for fullscreen.
struct Answers {
    HGLRC context = nullptr;
    std::optional<GLfloat> max_anisotropy;
    ShaderLocations attributes, uniforms;
    CompleteFramebuffers framebuffers;
};
Answers g_answers;

auto CurrentAnswers() -> Answers& {
    if (HGLRC context = wglGetCurrentContext(); context != g_answers.context) {
        g_answers = {};
        g_answers.context = context;
    }
    return g_answers;
}

// The tracking below goes on while remembering is off, so that it can be switched on at any time.

void WINAPI GetFloatHook(GLenum name, GLfloat* value) {
    if (name != kMaxAnisotropy || !g_remember) {
        g_real_get_float(name, value);
        return;
    }
    std::optional<GLfloat>& known = CurrentAnswers().max_anisotropy;
    if (!known) {
        GLfloat answer = 0;
        g_real_get_float(name, &answer);
        known = answer;
    }
    *value = *known;
}

auto WINAPI GetErrorHook() -> GLenum { return g_skip_errors ? GLenum{GL_NO_ERROR} : g_real_get_error(); }

auto WINAPI AttributeHook(GLuint program, const char* name) -> GLint {
    const auto ask = [&]() -> GLint { return g_real_attribute(program, name); };
    return g_remember ? CurrentAnswers().attributes.Find(program, name, ask) : ask();
}
auto WINAPI UniformHook(GLuint program, const char* name) -> GLint {
    const auto ask = [&]() -> GLint { return g_real_uniform(program, name); };
    return g_remember ? CurrentAnswers().uniforms.Find(program, name, ask) : ask();
}
void ForgetProgram(GLuint program) {
    Answers& answers = CurrentAnswers();
    answers.attributes.Forget(program);
    answers.uniforms.Forget(program);
}
void WINAPI LinkHook(GLuint program) {
    ForgetProgram(program);
    g_real_link(program);
}
void WINAPI DeleteProgramHook(GLuint program) {
    ForgetProgram(program);
    g_real_delete_program(program);
}

auto IsDrawTarget(GLenum target) -> bool { return target == kFramebuffer || target == kDrawFramebuffer; }

auto WINAPI CheckFramebufferHook(GLenum target) -> GLenum {
    CompleteFramebuffers& framebuffers = CurrentAnswers().framebuffers;
    if (g_remember && IsDrawTarget(target) && framebuffers.BoundIsComplete()) {
        return kFramebufferComplete;
    }
    const GLenum status = g_real_check_framebuffer(target);
    if (IsDrawTarget(target) && status == kFramebufferComplete) {
        framebuffers.SetBoundComplete();
    }
    return status;
}
void WINAPI BindFramebufferHook(GLenum target, GLuint framebuffer) {
    if (IsDrawTarget(target)) {
        CurrentAnswers().framebuffers.Bind(framebuffer);
    }
    g_real_bind_framebuffer(target, framebuffer);
}
// Attaching to the one for reading changes a framebuffer that isn't tracked, so forget them all then.
void AttachmentChanges(GLenum target) {
    CompleteFramebuffers& framebuffers = CurrentAnswers().framebuffers;
    if (IsDrawTarget(target)) {
        framebuffers.BoundChanged();
    } else {
        framebuffers.ForgetComplete();
    }
}
void WINAPI AttachTextureHook(GLenum target, GLenum attachment, GLenum kind, GLuint texture, GLint level) {
    AttachmentChanges(target);
    g_real_attach_texture(target, attachment, kind, texture, level);
}
void WINAPI AttachBufferHook(GLenum target, GLenum attachment, GLenum kind, GLuint buffer) {
    AttachmentChanges(target);
    g_real_attach_buffer(target, attachment, kind, buffer);
}
void WINAPI DeleteFramebuffersHook(GLsizei count, const GLuint* framebuffers) {
    for (GLsizei i = 0; i < count; ++i) {
        CurrentAnswers().framebuffers.Delete(framebuffers[i]);
    }
    g_real_delete_framebuffers(count, framebuffers);
}
// A deleted texture may have been attached to any of them.
void WINAPI DeleteTexturesHook(GLsizei count, const GLuint* textures) {
    CurrentAnswers().framebuffers.ForgetComplete();
    g_real_delete_textures(count, textures);
}

// By way of void(), the one function type that GCC lets you cast to anything.
using AnyFn = void (*)();

// The game asks Windows for each newer OpenGL function by name. It gets ours for these.
struct Replacement {
    const char* name;
    AnyFn hook;
    void (*set_real)(PROC function);
};
template <auto* real>
void SetReal(PROC function) {
    *real = reinterpret_cast<std::remove_pointer_t<decltype(real)>>(reinterpret_cast<AnyFn>(function));
}
template <auto* real, typename Function>
auto Replace(const char* name, Function hook) -> Replacement {
    return {.name = name, .hook = reinterpret_cast<AnyFn>(hook), .set_real = &SetReal<real>};
}

auto WINAPI GetAddressHook(LPCSTR name) -> PROC {
    static const std::array kReplacements = {
        Replace<&g_real_attribute>("glGetAttribLocation", &AttributeHook),
        Replace<&g_real_uniform>("glGetUniformLocation", &UniformHook),
        Replace<&g_real_link>("glLinkProgram", &LinkHook),
        Replace<&g_real_delete_program>("glDeleteProgram", &DeleteProgramHook),
        Replace<&g_real_check_framebuffer>("glCheckFramebufferStatus", &CheckFramebufferHook),
        Replace<&g_real_bind_framebuffer>("glBindFramebuffer", &BindFramebufferHook),
        Replace<&g_real_attach_texture>("glFramebufferTexture2D", &AttachTextureHook),
        Replace<&g_real_attach_buffer>("glFramebufferRenderbuffer", &AttachBufferHook),
        Replace<&g_real_delete_framebuffers>("glDeleteFramebuffers", &DeleteFramebuffersHook),
    };
    PROC function = g_real_get_address(name);
    if (function == nullptr) {
        return function;
    }
    for (const Replacement& replacement : kReplacements) {
        if (std::strcmp(name, replacement.name) == 0) {
            replacement.set_real(function);
            Log("drawing: answers for %s", name);
            return reinterpret_cast<PROC>(replacement.hook);
        }
    }
    return function;
}

}  // namespace

auto DriverQuestionsInit() -> bool {
    // Deleting textures first: without noticing that, the answers about framebuffers could be wrong. Those
    // only start with the last one.
    return PatchIat(addr::kIatGlDeleteTextures, &DeleteTexturesHook, &g_real_delete_textures) &&
           PatchIat(addr::kIatGlGetFloat, &GetFloatHook, &g_real_get_float) &&
           PatchIat(addr::kIatGlGetError, &GetErrorHook, &g_real_get_error) &&
           PatchIat(addr::kIatWglGetProcAddress, &GetAddressHook, &g_real_get_address);
}

void SetRememberAnswers(bool remember) { g_remember = remember; }
void SetSkipErrorChecks(bool skip) { g_skip_errors = skip; }

}  // namespace bsr
