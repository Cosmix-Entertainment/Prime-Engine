#include "Frustum.hpp"

#include <cmath>

// Column-major storage: element (row, col) lives at m[col * 4 + row].
// So "row r of the matrix" is m[r], m[4+r], m[8+r], m[12+r].
static inline float rowOf(const Mat4& m, int r, int col) {
    return m.m[col * 4 + r];
}

// Build one plane from a combination of matrix rows, then normalise it.
//
// WHY THE SIGN CONVENTION: the extracted plane has an INWARD-pointing normal
// after this combination, so a point is inside when dot(n, p) + d >= 0. That is
// the convention intersectsSphere() uses.
static void setPlane(float plane[4], float a, float b, float c, float d) {
    float length = std::sqrt(a * a + b * b + c * c);

    // A degenerate plane cannot happen with a real projection matrix, but
    // dividing by zero would produce NaN and make EVERY object invisible - a
    // catastrophic failure from a tiny cause. Guarding costs one compare.
    if (length < 1e-8f) {
        plane[0] = 0.0f; plane[1] = 0.0f; plane[2] = 0.0f; plane[3] = 0.0f;
        return;
    }

    float inv = 1.0f / length;
    plane[0] = a * inv;
    plane[1] = b * inv;
    plane[2] = c * inv;
    plane[3] = d * inv;
}

Frustum Frustum::fromViewProjection(const Mat4& vp) {
    Frustum f;

    // The four matrix rows, as vectors. These are combinations of the matrix's
    // entries, not the matrix's own rows in the mathematical sense - the naming
    // follows Gribb-Hartmann, where "row4" is the w row.
    float row1[4], row2[4], row3[4], row4[4];
    for (int c = 0; c < 4; ++c) {
        row1[c] = rowOf(vp, 0, c);
        row2[c] = rowOf(vp, 1, c);
        row3[c] = rowOf(vp, 2, c);
        row4[c] = rowOf(vp, 3, c);
    }

    // Each plane is row4 plus or minus one of the other rows. This is the
    // algebraic statement of "-w <= x <= w": the two sides of that inequality
    // are row4 +/- row1, and so on for y and z.
    setPlane(f.planes[Left],   row4[0] + row1[0], row4[1] + row1[1],
                              row4[2] + row1[2], row4[3] + row1[3]);
    setPlane(f.planes[Right],  row4[0] - row1[0], row4[1] - row1[1],
                              row4[2] - row1[2], row4[3] - row1[3]);
    setPlane(f.planes[Bottom], row4[0] + row2[0], row4[1] + row2[1],
                              row4[2] + row2[2], row4[3] + row2[3]);
    setPlane(f.planes[Top],    row4[0] - row2[0], row4[1] - row2[1],
                              row4[2] - row2[2], row4[3] - row2[3]);
    setPlane(f.planes[Near],   row4[0] + row3[0], row4[1] + row3[1],
                              row4[2] + row3[2], row4[3] + row3[3]);
    setPlane(f.planes[Far],    row4[0] - row3[0], row4[1] - row3[1],
                              row4[2] - row3[2], row4[3] - row3[3]);

    return f;
}

bool Frustum::intersectsSphere(const Vec3& centre, float radius) const {
    for (int i = 0; i < 6; ++i) {
        const float* p = planes[i];

        // Signed distance from the sphere's CENTRE to this plane.
        float distance = p[0] * centre.x + p[1] * centre.y + p[2] * centre.z + p[3];

        // If the whole sphere is beyond the plane, nothing it contains can be
        // visible. This is the only early-out: one failing plane is enough,
        // because being outside a single face of a convex volume means being
        // outside the volume.
        if (distance < -radius) return false;
    }
    return true;
}
