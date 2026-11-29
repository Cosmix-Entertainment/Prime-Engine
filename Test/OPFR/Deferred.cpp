
#include "Common.hpp"

namespace Prime::OPFR {

    // -----------------------------------------------------------------------
    // Deferred: write a G-buffer, then shade fullscreen from it.
    // -----------------------------------------------------------------------
    // The structural opposite of forward: geometry and lighting are separated, so
    // light cost no longer multiplies by object count. That is what it is here to
    // demonstrate - on a scene with thousands of lights it should pull ahead of
    // both forward paths, and on a scene with few lights it should lose, because
    // it pays G-buffer bandwidth for nothing.
    //
    // Four attachments: albedo, normal, world position, depth-as-colour. The
    // depth texture itself is a real depth attachment too, so the G-buffer pass
    // can depth-test normally.
    //
    // WHY THE LIGHT PASS IS A SEPARATE PROGRAM: it runs with no geometry at all,
    // over a fullscreen triangle, and reads the G-buffer. Reusing the forward
    // program would drag its varyings along for nothing.
    class Deferred : public Common {
        protected:
            Gpu::Program lightProgram;
            // The fullscreen triangle still needs a VAO in core profile: drawing
            // with VAO 0 raises INVALID_OPERATION even though there are no
            // attributes. Measured - that was the Deferred GL error and the zero
            // lit pixels.
            GLuint fullscreenVao = 0;
            GLint uGBufferAlbedo = -1, uGBufferNormal = -1, uGBufferPos = -1;
            GLint uGBufferDepth = -1, uBackground = -1;

            int ColourCount() override { return 4; }
            bool FloatColour() override { return true; }

            const char* Fragment() override {
                // G-buffer write. No shading happens here at all.
                //
                // Attachments 1..3, NOT 0..2. Attachment 0 is the composite the
                // light pass writes into, so putting G-buffer data there means the
                // light pass overwrites a G-buffer channel it still needs to read.
                // Getting this off by one was the whole 921k-pixel difference: the
                // light pass read the normal buffer as albedo.
                return R"GLSL(
in vec3 vWorld;
in vec3 vNormal;
in vec3 vColour;

layout(location = 1) out vec4 gAlbedo;
layout(location = 2) out vec4 gNormal;
layout(location = 3) out vec4 gPosition;

void main() {
    gAlbedo   = vec4(vColour, 1.0);
    gNormal   = vec4(normalize(vNormal), 1.0);
    gPosition = vec4(vWorld, 1.0);
}
)GLSL";
            }

            // Fullscreen light pass. A single oversized triangle covers the
            // screen with no vertex buffer: 3 vertices is cheaper than a quad's 6
            // and avoids a diagonal seam.
            const char* LightVertex() {
                return R"GLSL(
#version 460 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
            }

            const char* LightFragment() {
                return R"GLSL(
uniform sampler2D gAlbedo;
uniform sampler2D gNormal;
uniform sampler2D gPosition;
uniform sampler2D gDepth;
uniform vec3 background;
out vec4 frag;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    // A pixel still at the far plane had no geometry. Without this check the
    // pass shades the CLEAR value of the G-buffer as if it were a surface, so
    // the whole background comes out grey instead of the clear colour - which
    // was the entire "891988 pixels differ" figure, since the background is
    // most of the screen.
    if (texelFetch(gDepth, px, 0).r >= 1.0) { frag = vec4(background, 1.0); return; }

    vec3 albedo = texelFetch(gAlbedo, px, 0).rgb;
    vec3 N      = texelFetch(gNormal, px, 0).rgb;
    vec3 P      = texelFetch(gPosition, px, 0).rgb;
    // Shade exactly like the forward paths, from the same tile lists, so a
    // difference in the image is a bug, not a different model.
    frag = vec4(ShadeTiled(P, normalize(N), albedo, gl_FragCoord.xy), 1.0);
}
)GLSL";
            }

            void Submit(const Scene& scene) override {
                stats = Stats{};

                // Same tile lists as Forward+: the light assignment is not what
                // distinguishes deferred, only when shading happens.
                BuildTileLists(scene);

                std::vector<uint32_t> cubes, spheres;
                for (uint32_t i = 0; i < scene.objects.size(); i++) {
                    if (scene.objects[i].mesh == MESH_SPHERE) spheres.push_back(i);
                    else cubes.push_back(i);
                }
                stats.visible = (uint32_t)scene.objects.size();

                std::vector<Shared::ObjectGpu> packed = Shared::PackObjects(scene.objects);
                std::vector<Shared::ObjectGpu> reordered;
                reordered.reserve(packed.size());
                for (uint32_t i : cubes) reordered.push_back(packed[i]);
                for (uint32_t i : spheres) reordered.push_back(packed[i]);

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, objectBuffer);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                (GLsizeiptr)(reordered.size() * sizeof(Shared::ObjectGpu)),
                                reordered.data());

                // Pass 1: geometry into the G-buffer.
                DrawInstances(cube, (GLuint)cubes.size(), 0);
                DrawInstances(sphere, (GLuint)spheres.size(), (GLuint)cubes.size());

                // Pass 2: shade fullscreen from the G-buffer into attachment 0.
                // Depth test off and depth write off: nothing to test against.
                glUseProgram(lightProgram.id);
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glDrawBuffer(GL_COLOR_ATTACHMENT0);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, target.colour[1]);
                glUniform1i(uGBufferAlbedo, 0);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, target.colour[2]);
                glUniform1i(uGBufferNormal, 1);
                glActiveTexture(GL_TEXTURE2);
                glBindTexture(GL_TEXTURE_2D, target.colour[3]);
                glUniform1i(uGBufferPos, 2);
                // The depth attachment, so the pass can tell a real surface from
                // background. Unit 3 because 0..2 are the G-buffer channels.
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, target.depth);
                glUniform1i(uGBufferDepth, 3);
                glActiveTexture(GL_TEXTURE0);

                // Same clear colour BeginFrame used, so the background matches
                // the forward renderers exactly instead of coming out grey.
                glUniform3f(uBackground, 0.02f, 0.02f, 0.03f);

                // Rebinding the tile uniforms is required: they belong to the
                // light program, not the G-buffer program that set them before.
                glUniform2i(glGetUniformLocation(lightProgram.id, "tileSize"), tileSizeX, tileSizeY);
                glUniform1i(glGetUniformLocation(lightProgram.id, "tileCountX"), tileCountX);

                glBindVertexArray(fullscreenVao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                stats.drawCalls++;

                // Put the draw buffer back to ALL attachments and re-enable depth.
                // Without the restore the NEXT frame's geometry pass writes only
                // into attachment 0, so the G-buffer channels go stale and every
                // later frame shades the first frame's geometry - the second half
                // of why this renderer's image differed.
                GLenum all[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1,
                                  GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
                glDrawBuffers(4, all);
                glEnable(GL_DEPTH_TEST);
                glDepthMask(GL_TRUE);
            }

        public:
            Deferred() = default;
            ~Deferred() override { Gpu::Destroy(lightProgram); if (fullscreenVao) glDeleteVertexArrays(1, &fullscreenVao); }

            const char* Name() const override { return "Deferred"; }

            bool Prepare(int w, int h) override {
                if (!Common::Prepare(w, h)) return false;

                // A VAO with no attributes, purely so the fullscreen draw has
                // one bound. Core profile rejects a draw on VAO 0.
                fullscreenVao = Gpu::VertexArray();

                // The light program needs the same prelude (ShadeTiled lives in
                // it) but its own tiny vertex/fragment pair.
                std::string fragment = std::string(Shared::kPrelude) + LightFragment();
                lightProgram = Gpu::Build(LightVertex(), fragment.c_str(), "Deferred.light");
                if (!lightProgram.ok) {
                    error = lightProgram.log;
                    return false;
                }

                glUseProgram(lightProgram.id);
                uGBufferAlbedo = glGetUniformLocation(lightProgram.id, "gAlbedo");
                uGBufferNormal = glGetUniformLocation(lightProgram.id, "gNormal");
                uGBufferPos    = glGetUniformLocation(lightProgram.id, "gPosition");
                uGBufferDepth  = glGetUniformLocation(lightProgram.id, "gDepth");
                uBackground    = glGetUniformLocation(lightProgram.id, "background");
                return true;
            }
    };

    Renderer* MakeDeferred() { return new Deferred(); }

}
