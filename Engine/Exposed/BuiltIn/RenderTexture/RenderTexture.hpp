
#pragma once

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"

// ---------------------------------------------------------------------------
// RenderTexture - a place to render that is NOT the window.
// ---------------------------------------------------------------------------
// The window's own target (id 0) exists so the frame stops drawing into the
// swapchain: the scene renders into a texture the engine owns and a composite
// pass puts it on screen. That already decouples the frame from the swapchain,
// but the texture is still the window's size and dies with the window.
//
// This node goes one step further: it owns a target of ITS OWN size, and a
// window can present INTO it (Window::SetTarget). That is the shape every later
// effect needs - a reflection probe rendering at 512x512, a post chain at half
// resolution, a second camera at its own aspect. None of them want the window's
// resolution, and none of them want to be a window.
//
// The node is deliberately thin: a size, a clear colour, and the id. Everything
// that a target is actually made of (colour plane, depth plane, views,
// pipelines) stays inside Atmosphere, so nothing outside it has to know. That is
// the rule the whole abstraction was built on.
//
// NO 'const char* name' HERE - see Transform.hpp. Exposed owns a std::string
// name; redeclaring it HIDES the base member and both reflect as "name".
PrimeExposed(RenderTexture, Prime::Kinetic::Exposed) {

    public:
        // The target's own size. A RenderTexture keeps this size - it does not
        // follow the window, because that is the whole point of having one.
        int width = 1280;
        int height = 720;

        // What the target is cleared to before anything draws. Alpha is 1.
        float r = 0.0f, g = 0.0f, b = 0.0f;

        RenderTexture();
        virtual ~RenderTexture();

        // The target's id, for a caller that wants to present into it. 0 until
        // the first Process() has made the target, and 0 again after the
        // destructor frees it.
        uint64_t GetTarget();

        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and never gets called.
        //
        // WHY THE TARGET IS MADE HERE AND NOT IN OnReady: OnReady runs inside
        // Kinetic::Create, BEFORE the owner has written width/height/r/g/b. A
        // target made there would keep the defaults forever. Process runs every
        // frame, after the owner's writes, so the first one makes the target at
        // the real size and every later one pushes the fields in - the same
        // reflection-bypasses-setters rule as Transform3D.
        virtual void Process();

    private:
        uint64_t targetId = 0;
};
