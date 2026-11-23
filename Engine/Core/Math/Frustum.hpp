#pragma once

#include "math.h"

// ===========================================================================
// A view frustum, as six planes. The unit of visibility testing.
// ===========================================================================
//
// WHAT IT IS
// ----------
// The volume of world space a camera can see: a pyramid with its tip at the eye,
// cut off by the near and far planes. Anything entirely outside that volume
// cannot appear on screen, so it does not need to be drawn.
//
// WHY SIX PLANES AND NOT EIGHT CORNERS
// ------------------------------------
// A test against the eight corners is not enough: a shape can have all eight
// corners outside the frustum and still intersect it (the frustum's edge cuts
// through the middle of a long object). Planes are the correct primitive because
// "outside a convex volume" is exactly "on the wrong side of at least one of its
// boundary planes".
//
// HOW THE PLANES ARE FOUND
// ------------------------
// They are EXTRACTED from the combined view-projection matrix rather than built
// from the camera's fov/aspect/near/far numbers. This is the Gribb-Hartmann
// method, and the reason to prefer it is that it cannot drift out of step with
// the projection: if the camera later uses a different projection (orthographic,
// oblique, infinite far plane) the planes come out right anyway, because they
// are derived from the same matrix the GPU uses. Building them by hand from
// fov/aspect means two places must agree forever, and they will eventually not.
//
// The extraction: a clip-space point is inside when -w <= x,y,z <= w. Writing
// that as four inequalities and substituting the matrix's rows gives each plane
// directly as a combination of matrix rows. In COLUMN-MAJOR storage, "row i of
// the matrix" is m[i], m[4+i], m[8+i], m[12+i].
//
// WHY PLANES ARE NORMALISED
// -------------------------
// A plane's signed distance is dot(normal, p) + d, which is only a real distance
// when the normal is unit length. The extracted planes are not normalised, so
// the radius comparison would be off by an arbitrary factor per plane. Normalising
// makes "distance > radius" mean what it says.
struct Frustum {
    // Each plane: normal (xyz) and distance (w), normalised so dot(n,p)+d is a
    // true signed distance. A point is INSIDE when every plane's distance is
    // positive (or zero, on the boundary).
    float planes[6][4];

    enum Side { Left = 0, Right, Bottom, Top, Near, Far };

    // Build the six planes from a combined projection * view matrix.
    //
    // `vp` is COLUMN-MAJOR, the same layout the GPU receives - so this takes the
    // exact matrix the renderer already computed, not a copy in some other
    // convention.
    static Frustum fromViewProjection(const Mat4& vp);

    // Is a sphere at `centre` with `radius` visible?
    //
    // This is the whole test: for each plane, if the sphere is entirely on the
    // outside (signed distance < -radius), it cannot be seen and the answer is
    // false. If it survives all six, it is visible.
    //
    // WHY THE RADIUS IS SUBTRACTED: a sphere whose CENTRE is outside a plane can
    // still poke through it. Subtracting the radius asks "is the nearest point of
    // the sphere outside this plane?" rather than "is the centre?". Skipping that
    // would make objects pop out of existence at the screen edge.
    //
    // FALSE POSITIVES ARE FINE, FALSE NEGATIVES ARE NOT: this test can say
    // "visible" for something just off-screen (a sphere is a loose fit around an
    // L-shaped mesh), which wastes a little work. It must NEVER say "hidden" for
    // something visible, which would make geometry vanish. Every comparison here
    // is therefore conservative in the safe direction.
    bool intersectsSphere(const Vec3& centre, float radius) const;
};
