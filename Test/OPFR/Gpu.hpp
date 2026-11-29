
#pragma once

// ---------------------------------------------------------------------------
// Gpu.hpp - the thin GPU layer every OPFR test renderer sits on.
// ---------------------------------------------------------------------------
// WHY THIS EXISTS:
// Prime has no renderer yet - the engine only clears a window through GL. So the
// benchmark cannot borrow one; it needs its own primitives. This file is those
// primitives and nothing else: shaders, buffers, targets, timers, readback.
//
// WHY GL AND NOT NRI:
// NRI is the engine's long-term API, but it has no swapchain or pipeline code in
// Prime yet. GL here is already proven on this machine (compute, indirect-count
// draws, timer queries, MRT, SSBOs, runtime GLSL 460), so a GL harness measures
// the ALGORITHM without waiting for the NRI renderer. The measurement transfers;
// the API does not.
//
// WHY SHADERS COMPILE AT RUNTIME:
// there is no shader compiler on this box (no slangc, glslangValidator or glslc).
// GLSL 460 compiles in the driver instead, so the source strings live in the
// renderer .cpp files and are compiled by glShaderSource. That keeps the test
// self-contained: no build step for shaders, no binary asset to go stale.

#include <glad/glad.h>
#include <cstdint>
#include <string>
#include <vector>

namespace Prime::OPFR::Gpu {

    // A compiled shader program. 0 means it failed - check .ok before use.
    struct Program {
        GLuint id = 0;
        bool ok = false;
        std::string log;      // compiler/linker output, kept for the failure report
    };

    // Compiles one stage. The label is only for the error message: a failing
    // shader must name itself, or a 400-line shader log is unattributable.
    GLuint Compile(GLenum stage, const char* source, const char* label, std::string& log);

    // Builds a program from vertex + fragment source (pass nullptr for compute).
    // Returns .ok=false with .log filled on any failure.
    Program Build(const char* vertexSrc, const char* fragmentSrc, const char* label);
    Program BuildCompute(const char* computeSrc, const char* label);
    void Destroy(Program& p);

    // ---- buffers ---------------------------------------------------------
    // Every buffer helper returns the GL name and binds it once, so callers
    // never handle raw glGen/glBind pairs in the middle of render logic.
    GLuint Buffer(GLenum target, const void* data, size_t bytes, GLenum usage);
    // A storage buffer for compute to read or write. Binding point is explicit:
    // a mismatched binding between shader and host is a silent no-op.
    GLuint Storage(uint32_t bindingPoint, size_t bytes);
    // A vertex attribute in an existing VAO. INTEGER=true uses IPointer, which
    // matters for packed ids: a float-interpreted uint turns 16777217 into
    // 16777216 and silently picks the wrong object.
    void Attribute(GLuint vao, GLuint location, GLint components, GLenum type,
                   GLsizei stride, size_t offset, bool integer);

    GLuint VertexArray();

    // ---- render targets --------------------------------------------------
    // One colour target + optional depth, at a fixed size. Attachment count
    // drives glDrawBuffers: a deferred G-buffer needs 4, a forward pass 1.
    struct Target {
        GLuint fbo = 0;
        std::vector<GLuint> colour;   // [0] is always the composite/result
        GLuint depth = 0;
        int width = 0, height = 0;
        bool ok = false;
    };
    // FLOAT controls the colour attachment format. RGBA8 is fine for an image
    // (the composite), but a G-buffer needs RGBA16F: normals are -1..1 and world
    // positions run well past 1, and RGBA8 clamps both into 0..1. That clamping
    // was the Deferred renderer's whole pixel difference - every negative normal
    // component came back as 0, so surfaces shaded as if all faced one way.
    Target MakeTarget(int width, int height, int colourCount, bool withDepth,
                      bool floatColour = false);
    void Destroy(Target& t);
    void Bind(const Target& t);
    // Reads one colour attachment back to CPU memory. Always RGBA8 so the
    // caller compares byte-for-byte; a float target would round differently.
    std::vector<uint8_t> Readback(const Target& t, int attachment);

    // ---- timing ----------------------------------------------------------
    // A GPU timer. begin/end bracket the exact commands being measured, so the
    // number is the driver's own, not a CPU wall clock around a queue submit.
    struct Timer {
        GLuint query = 0;
    };
    Timer MakeTimer();
    void Begin(Timer& t);
    void End(Timer& t);
    // Blocks until the driver reports the result. Returns nanoseconds.
    uint64_t Result(Timer& t);
    void Destroy(Timer& t);

    // ---- misc ------------------------------------------------------------
    // Drains the GL error queue into one code, so a failure names its cause
    // rather than surfacing three passes later at an unrelated call.
    GLenum DrainErrors();
    const char* ErrorName(GLenum e);

}
