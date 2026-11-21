#pragma once

#include "../../Rendering/VisualInstance3D.hpp"

#include <SDL3/SDL.h>

#include "../../../Rendering/ShaderProgram.h"

#include "../../../Rendering/math.h"

// A triangle, as a scene node.
//
// Why this is a VisualInstance3D and not a bare GPU buffer: it needs to live
// in the tree so a window can own it, tick it, and draw it. That is the whole
// point of doing the triangle this way - it proves the object model reaches
// rendering.
//
// Why VisualInstance3D rather than Exposed directly: Exposed is the object
// system and knows nothing about matrices or the GPU. VisualInstance3D is the
// thin "this can be drawn" layer that adds draw(). A mesh is a thing in a
// scene, so it gets the visual base.
//
// Construction requires a live GPU device and a claimed window, because it
// uploads a vertex buffer and builds a pipeline. Create it after the window
// exists - and NEVER at namespace scope, or the GPU calls run before SDL has
// initialised and crash on a null function pointer.
PrimeExposed(Mesh, VisualInstance3D) {
    private:
        SDL_GPUBuffer* vertexBuffer = nullptr;
        ShaderProgram shader;

        // Where this mesh sits in the world. Used to build its model matrix.
        Vec3 offset = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 rotation = Vec3(0.0f, 0.0f, 0.0f);   // radians, XYZ order
        Vec3 scaleFactor = Vec3(1.0f, 1.0f, 1.0f);

        // Animation state. spinSpeed is radians per SECOND, not per frame -
        // update() multiplies it by ProtoInfo::deltaTime so the visual speed is
        // identical at 60 Hz and 144 Hz.
        Vec3 spinSpeed = Vec3(0.0f, 0.0f, 0.0f);

    public:
        Mesh();
        virtual ~Mesh();

        virtual void update();

        // Records this mesh's draw call into the enclosing frame.
        //
        // `ctx->viewProjection` is the camera's projection * view, supplied by
        // the window that owns this mesh. nullptr means no camera is in play,
        // in which case there is nothing to project against and the mesh draws
        // nothing - a mesh cannot invent a viewpoint.
        virtual void draw(FrameContext* ctx);

        bool ready() const;

        void setOffset(const Vec3& o);
        void setRotation(const Vec3& radians);
        void setScale(const Vec3& s);

        // Radians per second around each axis. (0,1,0) spins around Y.
        void setSpin(const Vec3& radiansPerSecond);
        Vec3 getRotation() const;
        Vec3 getOffset() const;
};
