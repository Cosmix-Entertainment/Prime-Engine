
#include "Common.hpp"

namespace Prime::OPFR {

    // -----------------------------------------------------------------------
    // Conventional forward: every light for every object, one instanced draw.
    // -----------------------------------------------------------------------
    // This is the baseline the other three must beat. It is deliberately the
    // simplest thing that works: no culling, no light assignment, no batching.
    // One draw, and the fragment shader loops over EVERY light in the scene.
    //
    // Why it is still instanced: an unbatched per-object loop would make the
    // baseline so slow that the comparison would be about draw-call overhead
    // rather than light handling. Instanced keeps the only difference between
    // this and Forward+ the light list.
    //
    // The light list for this renderer is simply "all of them", written into the
    // shared list buffer once per frame.
    class Forward : public Common {
        protected:
            const char* Fragment() override {
                // The shared prelude already defines Shade() and the light
                // store. This renderer only has to call it.
                return R"GLSL(
in vec3 vWorld;
in vec3 vNormal;
in vec3 vColour;

out vec4 frag;

void main() {
    // Colour arrives as an instanced attribute, so it is already correct for
    // this instance regardless of how the object buffer was ordered.
    frag = vec4(Shade(vWorld, normalize(vNormal), vColour), 1.0);
}
)GLSL";
            }

            void Submit(const Scene& scene) override {
                stats = Stats{};
                stats.visible = (uint32_t)scene.objects.size();

                // Every light, for every fragment: one contiguous run from 0.
                std::vector<int> all;
                all.reserve(scene.lights.size());
                for (size_t i = 0; i < scene.lights.size(); i++) all.push_back((int)i);

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, listBuffer);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                (GLsizeiptr)(all.size() * sizeof(int)), all.data());
                glUniform1i(uListOffset, 0);
                glUniform1i(uListCount, (GLint)all.size());
                stats.lightsPerPixel = (float)all.size();

                // One draw for the cubes, one for the spheres. Two calls total,
                // regardless of object count.
                std::vector<uint32_t> cubes, spheres;
                for (uint32_t i = 0; i < scene.objects.size(); i++) {
                    if (scene.objects[i].mesh == MESH_SPHERE) spheres.push_back(i);
                    else cubes.push_back(i);
                }

                // Instances must be contiguous for one call, so reorder the
                // object buffer into cubes-then-spheres and draw two ranges.
                std::vector<Shared::ObjectGpu> packed = Shared::PackObjects(scene.objects);
                std::vector<Shared::ObjectGpu> reordered;
                reordered.reserve(packed.size());
                for (uint32_t i : cubes) reordered.push_back(packed[i]);
                for (uint32_t i : spheres) reordered.push_back(packed[i]);

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, objectBuffer);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                (GLsizeiptr)(reordered.size() * sizeof(Shared::ObjectGpu)),
                                reordered.data());

                DrawInstances(cube, (GLuint)cubes.size(), 0);
                DrawInstances(sphere, (GLuint)spheres.size(), (GLuint)cubes.size());
            }

        public:
            const char* Name() const override { return "Forward"; }
    };

    Renderer* MakeForward() { return new Forward(); }

}
