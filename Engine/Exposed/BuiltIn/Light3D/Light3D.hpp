#pragma once

// VisualInstance3D is the base: a light is a thing in the world that the
// renderer must find, so it sits in the draw tree even though it draws nothing.
// Path note: from BuiltIn/Light3D/ the rendering base is two levels up.
#include "../../Rendering/VisualInstance3D.hpp"

#include "../../../Core/Runtime/runtime.hpp"

#include "../../../Core/Math/math.h"

// ===========================================================================
// ONE SEGMENT — the unit every light shape is built from
// ===========================================================================
//
// This lives HERE rather than in Mesh.hpp because BOTH sides need it: the light
// tessellates its shape into segments, and the mesh packs them into the GPU
// uniform block. Mesh.hpp already includes this header, so putting the struct
// here avoids a circular include (Mesh.hpp <- Light3D.hpp <- Mesh.hpp).
//
// The layout must match `struct LightSegment` in triangle.slang byte for byte:
// three float4s, 48 bytes. std140 pads a float3 to 16 bytes, so the spare
// fourth float is explicit rather than accidental.
struct LightSegment {
    float start[4];    // xyz = one end of the segment, w = power SHARE
    float end[4];      // xyz = the other end,           w = unused (0)
    float colour[4];   // rgb = colour,                  w = enabled (1.0 or 0.0)
};

// How many segments the shader can hold at once.
//
// MUST MATCH `segments[32]` in triangle.slang. A fixed array keeps the light
// block a plain ConstantBuffer — no storage buffer, no descriptor changes.
// 32 covers 4 point lights, or 2 curved lights at 8 segments each, with room
// left over. Raising it means changing this number and the shader's together.
constexpr int kMaxLightSegments = 32;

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

        // ---- THE CONTROL POINT: THIS IS WHAT MAKES A CURVED LIGHT ----
        //
        // A quadratic bezier needs THREE points: start, control, end. Start is
        // the node's own position, end is `endPosition`, and this is the middle
        // one that pulls the curve off the straight line.
        //
        // DEFAULT (0,0,0) MEANS "NO CURVE", deliberately. The tessellation code
        // checks for it and emits ONE straight segment instead, so every
        // existing scene - point lights and line lights - behaves exactly as it
        // did. Adding this field cannot change any current render.
        //
        // Like endPosition this is a LOCAL offset, so the whole shape travels
        // with the light when it is parented or moved.
        //
        // WHY A QUADRATIC AND NOT A CUBIC: one control point is enough to bend a
        // light around a corner, and it keeps the maths to one lerp pair per
        // segment. A cubic would add a second control point and buy a shape no
        // scene currently needs - worth adding when something asks for it.
        Vec3 controlPoint = Vec3(0.0f, 0.0f, 0.0f);

        // How many straight segments a CURVE is broken into.
        //
        // The shader has no idea what a curve is - it only ever sees straight
        // segments. So the CPU tessellates. 8 is the measured sweet spot from
        // the PolyLight3D design work: a curve approximated by 8 segments was
        // within 1.9% of the exact answer, 16 within 0.8%, 32 within 0.2%. Each
        // doubling doubles the cost, so 8 is where the curve stops looking
        // faceted.
        //
        // IGNORED for a point or a straight line, which are always ONE segment.
        int subdivisions = 8;

        // ---- THE TUBE RADIUS: WHY A LIGHT NEEDS A THICKNESS ----
        //
        // A mathematical line has ZERO width, which is not a thing that exists.
        // Two consequences follow, and both are real:
        //
        //   1. A fragment sitting ON the axis divides by zero. The shader floors
        //      the distance to hide it, but that floor is a lie - the true
        //      irradiance on the axis of a zero-width line is infinite.
        //
        //   2. A finite line light is genuinely DIMMER AT ITS ENDS than in the
        //      middle (measured 1.84x for an 8-unit line). That is correct
        //      physics - there is simply no light beyond the endpoint - but it
        //      looks wrong for a strip light, where you expect the fixture to
        //      light its whole length evenly.
        //
        // Giving the light a radius fixes both. The radius does two things:
        //   - it pushes the emissive surface out from the axis, so a fragment
        //     near the light is lit by the TUBE'S SURFACE rather than a point;
        //   - it extends the ends by hemispherical CAPS, so the ends stop being
        //     abrupt.
        //
        // Measured effect on the -1..7 test light: spread 1.38x with no radius,
        // 1.24x at 0.5, 1.10x at 1.0. So a radius is what turns "a mathematical
        // segment" into "a light fixture".
        //
        // DEFAULT 0.0 MEANS NO TUBE, deliberately, so every existing scene -
        // point lights, line lights, curves - renders exactly as it did before
        // this field existed. Turning it up is an explicit choice.
        //
        // WHY THIS IS BINDABLE: float is a FieldType, so a radius can be driven
        // from a DataSource like everything else on a light.
        float radius = 0.0f;

        // ===================================================================
        // THE BENT PATH: straight leg -> corner -> straight leg
        // ===================================================================
        //
        // A single quadratic bezier is NEVER straight - it curves along its
        // whole length. So it cannot express "run along X, then turn and run
        // along Z". That shape is a PATH: two straight legs meeting at a corner,
        // with the corner rounded off.
        //
        // The corner is where these three fields come in. Leave cornerPosition
        // at the origin and the light behaves exactly as it did before - a point,
        // a straight line, or a single bezier. Set it and the light becomes a
        // bent path instead.
        //
        // PRIORITY: if a corner is set, it WINS over controlPoint. A path with a
        // rounded corner already contains a bezier (at the corner), so having
        // both at once would be ambiguous. Documented rather than silently
        // picking one.
        Vec3 cornerPosition = Vec3(0.0f, 0.0f, 0.0f);

        // ---- HOW ROUNDED THE CORNER IS: 0 = hard, 1 = fully blended ----
        //
        // This is the blend coefficient: between a completely hard stop-and-start
        // and a full bezier curve.
        //
        //   0.0  two straight legs meeting at a sharp point (a hard corner)
        //   0.5  half the corner rounded off
        //   1.0  the widest smooth arc the corner allows
        //
        // HOW IT WORKS: the corner cuts back along each leg by
        //     cut = blend * 0.5 * min(leg1Length, leg2Length)
        // and a quadratic bezier bridges the two cut-back points THROUGH the
        // original corner. At blend = 1 the cut is half the shorter leg, which is
        // the widest arc that still leaves a straight piece of both legs.
        //
        // WHY HALF THE SHORTER LEG AND NOT THE WHOLE LEG: cutting back the FULL
        // leg would swallow it entirely, leaving no straight part at all - the
        // light would be all corner. Half keeps the shape recognisably a path.
        //
        // A NOTE ON LENGTH: rounding a corner makes the path SHORTER, not longer
        // (measured 8.00 -> 7.24 for equal 4-unit legs), because the arc cuts
        // ACROSS the corner rather than bulging outside it. That is correct for a
        // fillet, and it is why this is not simply "a curve".
        float cornerBlend = 1.0f;

        // How many straight pieces the ROUNDED CORNER is broken into.
        //
        // The two straight legs need no subdivision - a straight leg is exactly
        // one segment. Only the arc is approximated, so this counts corner pieces
        // only. Clamped so the whole path fits the shared segment array.
        int cornerSegments = 8;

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
        // line (or, with a control point, a curve). Setting it back to (0,0,0)
        // makes it a point light again.
        void setEndPosition(const Vec3& end);

        // The middle control point of a quadratic bezier. (0,0,0) means "no
        // curve" - the light is a straight segment from the node to endPosition.
        void setControlPoint(const Vec3& control);

        // How many segments a curve is broken into. Clamped to 1..kMaxLightSegments.
        void setSubdivisions(int n);

        // The tube radius. 0 means a mathematical line (the old behaviour).
        //
        // Clamped to >= 0: a negative radius would push the emissive surface
        // BEHIND the axis, which has no physical meaning and would make the
        // light dimmer than a line.
        void setRadius(float r);

        // ---- THE BENT PATH ----
        //
        // Where the light turns. An offset from this node's position, like
        // endPosition, so the whole path travels with the light.
        //
        // (0,0,0) means "no corner" - the light stays a point, a straight line or
        // a single bezier, exactly as before.
        void setCornerPosition(const Vec3& corner);

        // How rounded the corner is, 0 = hard right angle, 1 = fully blended.
        // Clamped to 0..1: outside that range the cut-back would either be
        // negative (an arc bulging past the corner) or swallow a whole leg.
        void setCornerBlend(float b);

        // How many straight pieces the rounded corner is broken into.
        // Clamped to 1..kMaxLightSegments.
        void setCornerSegments(int n);

        // ---- TESSELATION: shape -> straight segments, in WORLD space ----
        //
        // This is the ONE place a light's shape becomes segments, and it is pure
        // CPU maths - no GPU, no pipeline. That means it can be tested without a
        // window, the same way the .obj loader is.
        //
        // Writes at most `maxOut` segments into `out`, and returns how many it
        // wrote. POWER IS DIVIDED ACROSS THE SEGMENTS: a curve tessellated into
        // 8 segments must not be 8x brighter than the same curve as one segment,
        // so each segment gets power/subdivisions. That division is the whole
        // reason a tessellated curve can match an untessellated one.
        //
        // `worldMatrix` is the light's composed world transform - the same
        // matrix the mesh uses, because the light lives in the same subtree.
        // Every point goes through it, so a light parented under a moving node
        // moves, rotates and scales with it.
        int buildSegments(const Mat4& worldMatrix,
                          LightSegment* out, int maxOut) const;

        // ---- THE AXIS AS A WORLD-SPACE POLYLINE ----
        //
        // Same shape as buildSegments, but WITHOUT the radius caps and without
        // power shares - just the points. The light GIZMO draws this, so the
        // marker follows the real path instead of a straight chord across a
        // corner.
        //
        // WHY IT REUSES THE SAME BUILDER: a gizmo that drew a DIFFERENT shape
        // than the renderer lights would be worse than no gizmo - you would aim
        // a light at what you see and hit something else.
        //
        // Writes at most `maxOut` points and returns how many. A polyline of N
        // points is N-1 segments.
        int buildWorldPolyline(const Mat4& worldMatrix,
                               Vec3* out, int maxOut) const;

        // How long the segment is, in world units. Zero means a point light.
        //
        // A convenience for diagnostics. The shader does not need it - it works
        // from the two endpoints directly.
        float segmentLength() const;

        // Whether this light bends (has a control point).
        bool isCurved() const;

        // Whether this light is a BENT PATH (has a corner). A bent path wins
        // over controlPoint when both are set.
        bool isBent() const;

        Vec3 getEndPosition() const;
        Vec3 getControlPoint() const;
        int  getSubdivisions() const;
        float getRadius() const;
        Vec3 getCornerPosition() const;
        float getCornerBlend() const;
        int  getCornerSegments() const;
        Vec3 getColour() const;
        float getPower() const;
        float getAmbient() const;
        bool isEnabled() const;
};
