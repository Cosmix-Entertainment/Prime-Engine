#include "BezierCurve3D.hpp"

#include <cmath>

namespace Prime {

    // =======================================================================
    // DE CASTELJAU: evaluate a bezier of ANY degree
    // =======================================================================
    //
    // The textbook way to evaluate a bezier is Bernstein polynomials:
    //
    //     B(t) = SUM over i of  C(n,i) * (1-t)^(n-i) * t^i * P_i
    //
    // That needs binomial coefficients, which need a factorial table, and it
    // loses precision badly for high degrees. It also means a branch per degree
    // if the coefficients are hardcoded.
    //
    // DE CASTELJAU sidesteps all of it: repeatedly lerp neighbouring points
    // toward each other until one point is left. After k rounds there are n-k
    // points; the last one is the curve's value at t. It is numerically stable,
    // works for any number of control points with no coefficients at all, and
    // the code is the same length for a quadratic and for a 20-point path.
    //
    // WHY A SCRATCH BUFFER: de Casteljau destroys the points as it goes, so it
    // cannot work in place on the caller's data. The scratch buffer is a fixed
    // size on the stack - a curve of more points than that is clamped rather
    // than allocated, because a curve long enough to overflow this is already
    // past what the segment budget can render.
    static const int kMaxControlPoints = 64;

    static Vec3 deCasteljau(const std::vector<Vec3>& pts, float t) {
        int n = (int)pts.size();
        if (n == 0) return Vec3(0.0f, 0.0f, 0.0f);
        if (n == 1) return pts[0];
        if (n > kMaxControlPoints) n = kMaxControlPoints;

        Vec3 work[kMaxControlPoints];
        for (int i = 0; i < n; ++i) work[i] = pts[i];

        // Each round replaces n-k+1 points with n-k points, each a lerp of its
        // neighbours. After n-1 rounds exactly one point remains.
        for (int round = 1; round < n; ++round) {
            for (int i = 0; i < n - round; ++i) {
                work[i] = work[i] * (1.0f - t) + work[i + 1] * t;
            }
        }
        return work[0];
    }

    int BezierCurve3D::flatten(Vec3* out, int maxOut) const {
        if (out == nullptr || maxOut < 2) return 0;
        if (points.size() < 2) return 0;

        int n = subdivisions < 1 ? 1 : subdivisions;
        // n pieces need n+1 points, so the point budget caps the piece count.
        const int maxN = maxOut - 1;
        if (n > maxN) n = maxN;
        if (n < 1) return 0;

        for (int i = 0; i <= n; ++i) {
            out[i] = deCasteljau(points, (float)i / (float)n);
        }
        return n + 1;
    }

    float BezierCurve3D::length() const {
        if (points.size() < 2) return 0.0f;

        // MEASURE THE FLATTENED POLYLINE, not the gap between the ends.
        //
        // A curve that doubles back can be far longer than the straight line
        // from its first point to its last, so reporting that gap would be a
        // lie. This is the same reasoning Light3D::segmentLength() uses.
        Vec3 pts[kMaxControlPoints + 1];
        const int count = flatten(pts, kMaxControlPoints + 1);
        if (count < 2) return 0.0f;

        float total = 0.0f;
        for (int i = 0; i < count - 1; ++i) {
            const Vec3 d = pts[i + 1] - pts[i];
            total += std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z);
        }
        return total;
    }

}
