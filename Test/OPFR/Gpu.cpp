
#include "Gpu.hpp"

#include <cstdio>

namespace Prime::OPFR::Gpu {

    GLuint Compile(GLenum stage, const char* source, const char* label, std::string& log) {
        GLuint shader = glCreateShader(stage);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);

        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok) return shader;

        // Keep the whole log: a driver message names the line, and without it a
        // failed shader is just "something is wrong somewhere in 200 lines".
        GLint len = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        log.resize(len > 0 ? len : 1);
        glGetShaderInfoLog(shader, len, nullptr, log.data());
        log = std::string("[") + label + "] " + log;

        glDeleteShader(shader);
        return 0;
    }

    static Program Link(GLuint vertex, GLuint fragment, const char* label) {
        Program p;
        p.id = glCreateProgram();
        if (vertex) glAttachShader(p.id, vertex);
        if (fragment) glAttachShader(p.id, fragment);
        glLinkProgram(p.id);

        GLint ok = 0;
        glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
        if (ok) {
            p.ok = true;
        } else {
            GLint len = 0;
            glGetProgramiv(p.id, GL_INFO_LOG_LENGTH, &len);
            p.log.resize(len > 0 ? len : 1);
            glGetProgramInfoLog(p.id, len, nullptr, p.log.data());
            p.log = std::string("[") + label + "] link: " + p.log;
            glDeleteProgram(p.id);
            p.id = 0;
        }
        return p;
    }

    Program Build(const char* vertexSrc, const char* fragmentSrc, const char* label) {
        std::string log;
        GLuint vs = Compile(GL_VERTEX_SHADER, vertexSrc, label, log);
        GLuint fs = fragmentSrc ? Compile(GL_FRAGMENT_SHADER, fragmentSrc, label, log) : 0;

        if (!vs || (fragmentSrc && !fs)) {
            // Report the compile log rather than a link log: the failure is in
            // the source, and the link would only say "no valid object".
            Program p;
            p.log = log;
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            return p;
        }

        Program p = Link(vs, fs, label);
        // Shaders are reference-counted by the program once attached, so the
        // handles can go immediately and cannot leak.
        glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return p;
    }

    Program BuildCompute(const char* computeSrc, const char* label) {
        std::string log;
        GLuint cs = Compile(GL_COMPUTE_SHADER, computeSrc, label, log);
        if (!cs) {
            Program p;
            p.log = log;
            return p;
        }
        Program p = Link(cs, 0, label);
        glDeleteShader(cs);
        return p;
    }

    void Destroy(Program& p) {
        if (p.id) glDeleteProgram(p.id);
        p.id = 0;
        p.ok = false;
    }

    GLuint Buffer(GLenum target, const void* data, size_t bytes, GLenum usage) {
        GLuint id = 0;
        glGenBuffers(1, &id);
        glBindBuffer(target, id);
        glBufferData(target, (GLsizeiptr)bytes, data, usage);
        return id;
    }

    GLuint Storage(uint32_t bindingPoint, size_t bytes) {
        GLuint id = 0;
        glGenBuffers(1, &id);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, id);
        // DYNAMIC_COPY: the GPU writes it every frame and the host may read it.
        glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)bytes, nullptr, GL_DYNAMIC_COPY);
        // Binding here as well as at draw time is deliberate - an unbound
        // storage buffer reads as zeros, which looks like "the shader is wrong"
        // rather than "the buffer was never attached".
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, bindingPoint, id);
        return id;
    }

    void Attribute(GLuint vao, GLuint location, GLint components, GLenum type,
                   GLsizei stride, size_t offset, bool integer) {
        glBindVertexArray(vao);
        glEnableVertexAttribArray(location);
        // The buffer must be bound before this call: glVertexAttribPointer
        // captures whatever is bound to GL_ARRAY_BUFFER at the moment it runs.
        if (integer) {
            // IPointer for uint ids and flags. A float pointer turns 16777217
            // into 16777216 - the classic "wrong object picked at high ids".
            glVertexAttribIPointer(location, components, type, stride, (void*)offset);
        } else {
            glVertexAttribPointer(location, components, type, GL_FALSE, stride, (void*)offset);
        }
    }

    GLuint VertexArray() {
        GLuint id = 0;
        glGenVertexArrays(1, &id);
        // BIND IT NOW. GL_ELEMENT_ARRAY_BUFFER is VAO state: an index buffer
        // bound before any VAO exists goes to VAO 0 and the draw then has no
        // indices. This order is the whole reason the function exists.
        glBindVertexArray(id);
        return id;
    }

    Target MakeTarget(int width, int height, int colourCount, bool withDepth,
                      bool floatColour) {
        Target t;
        t.width = width;
        t.height = height;

        glGenFramebuffers(1, &t.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);

        // Attachment 0 is always RGBA8: it is the composite the readback and the
        // image comparison work on, and byte-exact is what makes two renderers
        // comparable. Only the G-buffer attachments need float, because they
        // carry normals (-1..1) and world positions that RGBA8 would clamp.
        std::vector<GLenum> drawBuffers;
        for (int i = 0; i < colourCount; i++) {
            bool asFloat = floatColour && i > 0;
            GLuint tex = 0;
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            if (asFloat) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
                             GL_RGBA, GL_FLOAT, nullptr);
            } else {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i,
                                   GL_TEXTURE_2D, tex, 0);
            t.colour.push_back(tex);
            drawBuffers.push_back(GL_COLOR_ATTACHMENT0 + i);
        }
        if (colourCount) glDrawBuffers(colourCount, drawBuffers.data());

        if (withDepth) {
            glGenTextures(1, &t.depth);
            glBindTexture(GL_TEXTURE_2D, t.depth);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0,
                         GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                   GL_TEXTURE_2D, t.depth, 0);
        }

        t.ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return t;
    }

    void Destroy(Target& t) {
        for (GLuint tex : t.colour) if (tex) glDeleteTextures(1, &tex);
        if (t.depth) glDeleteTextures(1, &t.depth);
        if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
        t.colour.clear();
        t.depth = 0;
        t.fbo = 0;
        t.ok = false;
    }

    void Bind(const Target& t) {
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glViewport(0, 0, t.width, t.height);
    }

    std::vector<uint8_t> Readback(const Target& t, int attachment) {
        std::vector<uint8_t> px((size_t)t.width * t.height * 4, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        // READ_FRAMEBUFFER must name the source before glReadBuffer, or the read
        // comes from whatever the draw framebuffer happens to be.
        glReadBuffer(GL_COLOR_ATTACHMENT0 + attachment);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return px;
    }

    Timer MakeTimer() {
        Timer t;
        glGenQueries(1, &t.query);
        return t;
    }

    void Begin(Timer& t) {
        glBeginQuery(GL_TIME_ELAPSED, t.query);
    }

    void End(Timer& t) {
        // glEndQuery takes no handle: it closes whatever query is ACTIVE for the
        // target. The timer is passed anyway so Begin and End read as a pair, and
        // so this can assert the handle if it ever needs to.
        (void)t;
        glEndQuery(GL_TIME_ELAPSED);
    }

    uint64_t Result(Timer& t) {
        // Spin on availability rather than glFinish: finish would also wait for
        // unrelated work, which inflates the number being measured.
        GLint available = 0;
        while (!available) glGetQueryObjectiv(t.query, GL_QUERY_RESULT_AVAILABLE, &available);

        GLuint64 ns = 0;
        glGetQueryObjectui64v(t.query, GL_QUERY_RESULT, &ns);
        return (uint64_t)ns;
    }

    void Destroy(Timer& t) {
        if (t.query) glDeleteQueries(1, &t.query);
        t.query = 0;
    }

    GLenum DrainErrors() {
        // Keep the FIRST error: later ones are usually fallout from it.
        GLenum first = GL_NO_ERROR;
        for (;;) {
            GLenum e = glGetError();
            if (e == GL_NO_ERROR) break;
            if (first == GL_NO_ERROR) first = e;
        }
        return first;
    }

    const char* ErrorName(GLenum e) {
        switch (e) {
            case GL_NO_ERROR:                      return "none";
            case GL_INVALID_ENUM:                  return "INVALID_ENUM";
            case GL_INVALID_VALUE:                 return "INVALID_VALUE";
            case GL_INVALID_OPERATION:             return "INVALID_OPERATION";
            case GL_INVALID_FRAMEBUFFER_OPERATION: return "INVALID_FRAMEBUFFER_OPERATION";
            case GL_OUT_OF_MEMORY:                 return "OUT_OF_MEMORY";
            default:                               return "unknown";
        }
    }

}
