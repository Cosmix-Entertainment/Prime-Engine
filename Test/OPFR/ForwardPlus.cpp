
#include "Common.hpp"

namespace Prime::OPFR {

    // -----------------------------------------------------------------------
    // Forward+ (tiled): a per-tile light list, then one instanced draw.
    // -----------------------------------------------------------------------
    // This is the baseline OPFR has to beat. It already does the two things that
    // matter for light cost - cull lights per screen tile, and draw everything
    // in two calls - so a win over this is a win over a real tiled forward, not
    // over a straw man.
    //
    // The tile lists come from Common::BuildTileLists, which is shared with the
    // deferred renderer. Same lists, different shading path: that is what makes
    // "Forward+ vs Deferred" a fair comparison of shading structure.
    class ForwardPlus : public Common {
        protected:
            const char* Fragment() override {
                // ShadeTiled reads the tile list for this fragment's tile. The
                // prelude provides it, so this shader stays four lines.
                return R"GLSL(
in vec3 vWorld;
in vec3 vNormal;
in vec3 vColour;

out vec4 frag;

void main() {
    frag = vec4(ShadeTiled(vWorld, normalize(vNormal), vColour, gl_FragCoord.xy), 1.0);
}
)GLSL";
            }

            void Submit(const Scene& scene) override {
                stats = Stats{};

                // Cull per tile first. stats.lightsPerPixel is filled by the
                // builder: the mean list length is the number OPFR must not
                // exceed, and reporting it here makes a loose list visible.
                BuildTileLists(scene);

                // Reorder cubes-then-spheres so each mesh is one contiguous
                // instance range and the whole frame is two draws.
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

                DrawInstances(cube, (GLuint)cubes.size(), 0);
                DrawInstances(sphere, (GLuint)spheres.size(), (GLuint)cubes.size());
            }

        public:
            const char* Name() const override { return "ForwardPlus"; }
    };

    Renderer* MakeForwardPlus() { return new ForwardPlus(); }

}
