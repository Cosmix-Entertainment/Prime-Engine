
#include "Common.hpp"

#include <cmath>

namespace Prime::OPFR {

    Common::~Common() {
        Gpu::Destroy(program);
        Gpu::Destroy(target);
        // Through Shared::Destroy, so the VAO AND its buffers all go. Deleting
        // the VAO alone leaked the vertex and index buffers.
        Shared::Destroy(cube);
        Shared::Destroy(sphere);
        if (lightBuffer) glDeleteBuffers(1, &lightBuffer);
        if (objectBuffer) glDeleteBuffers(1, &objectBuffer);
        if (listBuffer) glDeleteBuffers(1, &listBuffer);
        if (tileOffsetBuffer) glDeleteBuffers(1, &tileOffsetBuffer);
        if (tileCountBuffer) glDeleteBuffers(1, &tileCountBuffer);
    }

    bool Common::Prepare(int w, int h) {
        width = w;
        height = h;

        // The fragment shader is supplied by the subclass through Fragment().
        // kVertex is shared: same transform, same varyings, every renderer.
        //
        // The PRELUDE MUST BE PREPENDED HERE, not left to each renderer. It
        // carries the #version line, the light store and Shade()/ShadeTiled().
        // Without it the fragment source starts at `in vec3 vWorld` and the
        // driver assumes GLSL 1.10, where `out` and `layout` do not exist - the
        // measured failure was "out can't be used with non-varying frag" plus
        // "undefined variable Shade" in all four renderers.
        std::string fragment = std::string(Shared::kPrelude) + Fragment();
        program = Gpu::Build(Shared::kVertex, fragment.c_str(), Name());
        if (!program.ok) {
            error = program.log;
            return false;
        }

        // One colour target plus depth. A renderer needing a G-buffer overrides
        // ColourCount() to ask for more, and FloatColour() if it stores values
        // outside 0..1 (normals, world positions).
        target = Gpu::MakeTarget(w, h, ColourCount(), true, FloatColour());
        if (!target.ok) {
            error = "framebuffer incomplete";
            return false;
        }

        Shared::MeshData cubeData = Shared::MakeCube(1.0f);
        Shared::MeshData sphereData = Shared::MakeSphere(16, 24, 0.5f);
        cube = Shared::Upload(cubeData);
        sphere = Shared::Upload(sphereData);

        // Buffers are sized for the largest scene the harness runs. Growing them
        // per frame would put an allocation inside the timed region.
        lightBuffer = Gpu::Storage(0, 4096 * sizeof(Shared::LightGpu));
        objectBuffer = Gpu::Storage(4, 65536 * sizeof(Shared::ObjectGpu));

        // Tile buffers exist for every renderer so a tiled one never has to
        // allocate mid-frame; the forward renderer simply leaves them unused.
        tileCountX = (w + tileSizeX - 1) / tileSizeX;
        tileCountY = (h + tileSizeY - 1) / tileSizeY;
        int tiles = tileCountX * tileCountY;

        // The light list holds one index per (tile, light) pair in the worst
        // case, so it has to be sized from BOTH counts. A flat 1MB was 262144
        // ints and S4 (3600 tiles x 2006 lights) can need 7.2 million - the
        // counts then pointed far past the end of the buffer and the tiled
        // renderers read garbage, which is why S4 showed 6.9 lights per tile
        // instead of ~2000 and drew a nearly black frame.
        listBuffer = Gpu::Storage(1, (size_t)tiles * 2048 * sizeof(int));

        tileOffsets.assign(tiles, 0);
        tileCounts.assign(tiles, 0);
        tileOffsetBuffer = Gpu::Storage(2, tiles * sizeof(int));
        tileCountBuffer = Gpu::Storage(3, tiles * sizeof(int));

        glUseProgram(program.id);
        if (!BindUniforms()) return false;

        // Instanced attributes. Locations 2..5 are the model matrix, 6 is the
        // colour, 7 is the object id. Divisor 1 makes each one advance per
        // INSTANCE rather than per vertex.
        //
        // Doing this for both meshes is not duplication for its own sake: a
        // divisor and pointer are VAO state, so each VAO needs its own copy.
        GLuint meshes[2] = { cube.vao, sphere.vao };
        for (GLuint vao : meshes) {
            glBindVertexArray(vao);
            glBindBuffer(GL_ARRAY_BUFFER, objectBuffer);
            for (int i = 0; i < 4; i++) {
                glEnableVertexAttribArray(2 + i);
                glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE,
                                      sizeof(Shared::ObjectGpu),
                                      (void*)(sizeof(float) * 4 * i));
                glVertexAttribDivisor(2 + i, 1);
            }
            // Colour at 6: offset 64 bytes, straight after the 16-float matrix.
            glEnableVertexAttribArray(6);
            glVertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, sizeof(Shared::ObjectGpu),
                                  (void*)(sizeof(float) * 16));
            glVertexAttribDivisor(6, 1);

            // Id at 7 is an INTEGER attribute, so it uses IPointer. Reading a
            // uint through a float pointer loses the low bits past 16777216 and
            // would name the wrong object.
            glEnableVertexAttribArray(7);
            glVertexAttribIPointer(7, 1, GL_UNSIGNED_INT, sizeof(Shared::ObjectGpu),
                                   (void*)(sizeof(float) * 19));
            glVertexAttribDivisor(7, 1);
        }
        glBindVertexArray(0);

        return Gpu::DrainErrors() == GL_NO_ERROR;
    }

    bool Common::BindUniforms() {
        // Resolve once. A missing uniform is reported rather than left at -1,
        // because glUniform on -1 is silently ignored and the frame goes black
        // with no error at all.
        uViewProjection = glGetUniformLocation(program.id, "viewProjection");
        uCameraPos      = glGetUniformLocation(program.id, "cameraPos");
        uLightCount     = glGetUniformLocation(program.id, "lightCount");
        uListOffset     = glGetUniformLocation(program.id, "lightListOffset");
        uListCount      = glGetUniformLocation(program.id, "lightListCount");
        uTileSize       = glGetUniformLocation(program.id, "tileSize");
        uTileCountX     = glGetUniformLocation(program.id, "tileCountX");

        if (uViewProjection < 0) { error = "uniform viewProjection missing"; return false; }
        return true;
    }

    void Common::Upload(const Scene& scene) {
        std::vector<Shared::ObjectGpu> objects = Shared::PackObjects(scene.objects);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, objectBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                        (GLsizeiptr)(objects.size() * sizeof(Shared::ObjectGpu)),
                        objects.data());

        std::vector<Shared::LightGpu> lights = Shared::PackLights(scene.lights);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, lightBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                        (GLsizeiptr)(lights.size() * sizeof(Shared::LightGpu)),
                        lights.data());

        glUniform1i(uLightCount, (GLint)lights.size());
    }

    void Common::BeginFrame() {
        Gpu::Bind(target);
        glClearColor(0.02f, 0.02f, 0.03f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
    }

    void Common::DrawInstances(const Shared::Mesh& mesh, GLuint count, GLuint baseInstance) {
        if (count == 0) return;
        glBindVertexArray(mesh.vao);
        glDrawElementsInstancedBaseInstance(GL_TRIANGLES, (GLsizei)mesh.indexCount,
                                            GL_UNSIGNED_INT, nullptr, (GLsizei)count,
                                            baseInstance);
        stats.drawCalls++;
    }

    void Common::BuildTileLists(const Scene& scene) {
        // For every tile, the lights whose sphere of influence reaches it. The
        // influence bound is the light's own radius plus its reach, so a capsule
        // is bounded by its endpoints - the reason geometric lights cull better
        // than treating every light as a sphere at one point.
        std::vector<int> offsets(tileOffsets.size(), 0);
        std::vector<int> counts(tileCounts.size(), 0);
        std::vector<int> list;

        float tileWorldX = (float)width / (float)tileCountX;
        float tileWorldY = (float)height / (float)tileCountY;

        // BROAD PHASE: bin each light into the tiles it can reach, once. The
        // scan below then only visits the lights already known to touch a tile.
        //
        // WHY THIS EXISTS: the straightforward "for every tile, for every light"
        // loop is O(tiles x lights) - 3600 x 6 = 21,600 projections per frame on
        // even a 6-light scene. Measured at 0.36 ms/frame of pure CPU, and the
        // GPU timer brackets Render(), so all of it was charged to the renderer:
        // ForwardPlus read 0.138 ms against Forward's 0.031 ms on S2, purely on
        // bookkeeping. Binning turns it into O(lights x covered tiles).
        const Mat4 vp = scene.camera.ViewProjection(width, height);

        std::vector<std::vector<int>> perTile(offsets.size());
        std::vector<int> behindCamera;

        for (size_t l = 0; l < scene.lights.size(); l++) {
            const Light& light = scene.lights[l];
            Vec3 mid = (light.a + light.b) * 0.5f;
            float clip[4];
            for (int k = 0; k < 4; k++) {
                clip[k] = vp.m[k] * mid.x + vp.m[4 + k] * mid.y +
                          vp.m[8 + k] * mid.z + vp.m[12 + k];
            }
            // Behind the camera: add it to every tile. Cheap to keep than to
            // reason about, and the shader's cosine clamp kills it anyway.
            if (clip[3] <= 0.0f) { behindCamera.push_back((int)l); continue; }

            float sx = (clip[0] / clip[3] * 0.5f + 0.5f) * width;
            float sy = (clip[1] / clip[3] * 0.5f + 0.5f) * height;
            // LightReach is in WORLD units, but the binning below works in
            // PIXELS. Dividing by clip.w is the perspective divide: a world
            // distance shrinks on screen the further away it is. Without this
            // the reach was read as pixels, so it came out ~10x too small and
            // almost every light missed almost every tile - measured 0.2 lights
            // per tile on S7 and a near-black frame from the tiled renderers.
            float reachPx = (Shared::LightReach(light) / clip[3]) * height * 0.5f;

            int x0 = (int)std::floor((sx - reachPx) / tileWorldX);
            int x1 = (int)std::floor((sx + reachPx) / tileWorldX);
            int y0 = (int)std::floor((sy - reachPx) / tileWorldY);
            int y1 = (int)std::floor((sy + reachPx) / tileWorldY);
            x0 = std::max(x0, 0); x1 = std::min(x1, tileCountX - 1);
            y0 = std::max(y0, 0); y1 = std::min(y1, tileCountY - 1);

            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++)
                    perTile[(size_t)y * tileCountX + x].push_back((int)l);
        }

        // Pack the per-tile lists into one contiguous run. Every tile gets a
        // slice, even an empty one, so the shader can index unconditionally.
        for (size_t t = 0; t < offsets.size(); t++) {
            offsets[t] = (int)list.size();
            for (int l : behindCamera) list.push_back(l);
            for (int l : perTile[t]) list.push_back(l);
            counts[t] = (int)(list.size() - (size_t)offsets[t]);
        }

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, listBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                        (GLsizeiptr)(list.size() * sizeof(int)), list.data());
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, tileOffsetBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                        (GLsizeiptr)(offsets.size() * sizeof(int)), offsets.data());
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, tileCountBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                        (GLsizeiptr)(counts.size() * sizeof(int)), counts.data());

        glUniform2i(uTileSize, tileSizeX, tileSizeY);
        glUniform1i(uTileCountX, tileCountX);

        // Report the mean lights per tile: the number that says whether the list
        // is tight, and the one OPFR has to beat.
        float sum = 0;
        for (int c : counts) sum += (float)c;
        stats.lightsPerPixel = counts.empty() ? 0.0f : sum / (float)counts.size();
    }

    void Common::Render(const Scene& scene, float dt) {
        // dt is unused HERE on purpose: the caller advances the scene with
        // Animate() before this runs, outside the GPU timer, so every renderer
        // pays that cost identically and none of it lands in a measurement.
        (void)dt;

        glUseProgram(program.id);
        glUniformMatrix4fv(uViewProjection, 1, GL_FALSE,
                           scene.camera.ViewProjection(width, height).m);
        glUniform3fv(uCameraPos, 1, &scene.camera.eye.x);

        Upload(scene);
        BeginFrame();

        // Bind the shared storage once per frame; the renderers only fill the
        // lists and choose instance ranges.
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, lightBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, listBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, tileOffsetBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, tileCountBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, objectBuffer);

        Submit(scene);
    }

    std::vector<uint8_t> Common::Pixels() {
        return Gpu::Readback(target, 0);
    }

}
