#pragma once

// VisualInstance3D is the base: a light is a thing in the world that the
// renderer must find, so it sits in the draw tree even though it draws nothing.
// Path note: from BuiltIn/Light3D/ the rendering base is two levels up.
#include "../../Rendering/VisualInstance3D.hpp"

#include "../../../Core/Runtime/runtime.hpp"

#include "../../../Core/Math/math.h"

// ===========================================================================
// A light, as a scene node.
// ===========================================================================
//
// WHY A NODE AND NOT A GLOBAL
// ---------------------------
// A light is a thing in the world. It has a position, it can be moved, it can be
// animated, it can be parented to something and deleted. Prime's rule is that
// anything with a place in the world is a node - so a light is an Exposed, not a
// global "the sun".
//
// WHY IT DOES NOT DRAW
// --------------------
// A light has no geometry, so it never records a draw call. It is a
// VisualInstance3D only because it is a thing in the world that the renderer
// needs to find; a window walks its visual children and collects the lights
// before drawing anything else.
//
// WHAT THE FIELDS ARE, AND WHY EACH ONE IS BINDABLE
// -------------------------------------------------
// Every field here is a type `classify<T>()` understands (Vec3, float, bool),
// so a light can be BOUND to a DataSource, driven by a curve, or animated by
// another node without writing any code. A field that could not be bound would
// be a field that cannot be driven - which is the whole point of the binding
// system.
//
// THIS IS A POINT LIGHT, AND THAT IS DELIBERATE
// ---------------------------------------------
// The design goal is PolyLight3D: a light whose shape is geometry, so a line, a
// bezier curve and an area all become possible. That design rests on one fact,
// verified numerically before any of this was written:
//
//     irradiance from an emissive SEGMENT (a, b) at point p
//         -> nearest point on the segment, inverse-square, cosine with normal
//
// and as the segment's endpoints converge, that formula becomes EXACTLY the
// point-light formula. Measured: half-length 0.5 / 0.1 / 0.01 / 0.001 all gave
// 2.500000 against a point light's 2.5000.
//
// So a point light is a segment of length ZERO. That is why this class has a
// single `position` and no radius: it is the degenerate case of the segment
// model, and the segment model is what the shader already implements. When
// PolyLight3D lands it will add an `endPosition`, and a point light becomes the
// light whose two endpoints are equal - no second code path, no `if` in the
// shader.
PrimeExposed(Light3D, VisualInstance3D) {
    private:
        // NOTE: a light has NO `position` field of its own any more.
        //
        // It used to. That was a duplication: every visual node now owns a
        // Transform3D component (see VisualInstance3D), so a light's position
        // lives there like everything else's - and, crucially, it now COMPOSES.
        // A light parented under a moving node moves with it, which was
        // impossible before.
        //
        // Use setPosition()/getPosition() (inherited), or transform()->position.

        // Colour, linear RGB in 0..1. Not a Vec4 because alpha is meaningless
        // for a light, and Vec4 is not a bindable FieldType.
        Vec3 colour = Vec3(1.0f, 1.0f, 1.0f);

        // How bright. Multiplied into the colour, then divided by distance
        // squared in the shader. 1.0 is a reasonable indoor light.
        float power = 1.0f;

        // A floor on the brightness, so a face pointing away from every light is
        // dark grey rather than pure black. Without it an unlit surface is
        // indistinguishable from a broken pipeline.
        float ambient = 0.15f;

        // Off without being deleted. Bindable, so a light can be switched by a
        // trigger without any code.
        bool enabled = true;

        // ---- THE SECOND ENDPOINT: THIS IS WHAT MAKES A LINE LIGHT ----
        //
        // A light is a SEGMENT from the node's own position to this point. That
        // is the whole PolyLight3D model, and it needs NO shader change: the
        // fragment shader already finds the nearest point on a segment (a,b) and
        // applies inverse-square falloff from it. A point light is simply the
        // case where a == b.
        //
        // DEFAULT (0,0,0) IS A POINT LIGHT, deliberately. It equals the node's
        // position, so the segment collapses and every existing scene behaves
        // exactly as it did. Adding this field cannot change any current render.
        //
        // WHY RELATIVE TO THE NODE, NOT A WORLD COORDINATE: the endpoint is part
        // of the light, so it must travel with it. Stored as a world point, a
        // light parented under a moving node would have its start move and its
        // end stay behind - the segment would stretch and swing wildly. As a
        // local offset, both endpoints go through the light's transform together
        // and the whole segment follows whatever the light is attached to.
        //
        // WHY THIS IS BINDABLE: Vec3 is a FieldType, so a line light can be
        // driven entirely from data - a DataSource, or a binding - with no code.
        Vec3 endPosition = Vec3(0.0f, 0.0f, 0.0f);

    public:
        Light3D();
        virtual ~Light3D();

        // Colour, power, ambient and enabled are settable at runtime; all are
        // also bindable. Position comes from the inherited transform.
        void setColour(const Vec3& c);
        void setPower(float p);
        void setAmbient(float a);
        void setEnabled(bool e);

        // Where the light segment ends, as an offset from this node's position.
        //
        // Setting this to anything other than the origin turns the light into a
        // line (or, with several lights chained, a curve). Setting it back to
        // (0,0,0) makes it a point light again.
        void setEndPosition(const Vec3& end);

        // How long the segment is, in world units. Zero means a point light.
        //
        // A convenience for diagnostics and for the eventual power division: when
        // a curve is tessellated into N segments, power must be divided by N or
        // brightness changes with tessellation density. One segment needs no
        // division, which is why the render path does not divide today.
        float segmentLength() const;

        Vec3 getEndPosition() const;
        Vec3 getColour() const;
        float getPower() const;
        float getAmbient() const;
        bool isEnabled() const;
};
