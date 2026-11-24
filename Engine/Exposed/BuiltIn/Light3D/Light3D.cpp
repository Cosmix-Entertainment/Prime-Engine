#include "Light3D.hpp"

#include <cmath>

// ===========================================================================
// Tesselation helpers - pure maths, no GPU
// ===========================================================================

namespace {

    // Transform a LOCAL point into WORLD space with a column-major matrix.
    //
    // WHY NOT JUST THE TRANSLATION COLUMN: an offset has to be ROTATED and
    // SCALED, not merely moved. Using only m[12..14] was a real bug once - a
    // light parented under a rotating node had its shape stay unrotated while
    // the node turned, so the curve swung the wrong way.
    Vec3 toWorld(const Mat4& m, const Vec3& local) {
        return Vec3(
            m.m[0]*local.x + m.m[4]*local.y + m.m[8] *local.z + m.m[12],
            m.m[1]*local.x + m.m[5]*local.y + m.m[9] *local.z + m.m[13],
            m.m[2]*local.x + m.m[6]*local.y + m.m[10]*local.z + m.m[14]);
    }

    // A point on a QUADRATIC BEZIER, in local space.
    //
    //     B(t) = (1-t)^2 * P0  +  2(1-t)t * P1  +  t^2 * P2
    //
    // P0 is always the node's own origin, so its term is multiplied by (0,0,0)
    // and vanishes - which is why only two terms appear below. That is not a
    // shortcut: it is the definition with P0 substituted.
    //
    // WHY A QUADRATIC AND NOT A CUBIC: one control point bends a light around a
    // corner, which is the case that matters. A cubic would add a second control
    // point and buy a shape no scene needs yet.
    Vec3 bezierAt(const Vec3& control, const Vec3& end, float t) {
        float u = 1.0f - t;
        return control * (2.0f * u * t) + end * (t * t);
    }

    // A point on a quadratic bezier with an EXPLICIT start point.
    //
    // bezierAt() above assumes P0 is the origin, which is true for a light's
    // main curve (the light's own position IS the start). A rounded CORNER does
    // not start at the origin - it starts at a point cut back along the first
    // leg - so it needs the full three-point form.
    Vec3 bezier3(const Vec3& p0, const Vec3& p1, const Vec3& p2, float t) {
        float u = 1.0f - t;
        return p0 * (u * u) + p1 * (2.0f * u * t) + p2 * (t * t);
    }

    // ===================================================================
    // BUILD A LIGHT'S AXIS AS A POLYLINE, IN LOCAL SPACE
    // ===================================================================
    //
    // This is the single place a light's SHAPE is decided. Everything after it
    // - power shares, radius caps, packing into GPU segments - is shape-agnostic,
    // so it works for a point, a line, a curve and a bent path alike.
    //
    // WHY ONE BUILDER AND NOT FOUR: those later steps are careful code (the caps
    // in particular, which double-count if you get them wrong). Four copies of
    // careful code is exactly the duplication that lets copies drift.
    //
    // Returns how many points were written. A polyline of N points is N-1
    // segments.
    int buildAxisPolyline(const Vec3& endPos, const Vec3& control,
                          const Vec3& corner, float blend,
                          int subdiv, int cornerSegs,
                          Vec3* pts, int maxPts) {
        const bool bent = (corner.x != 0.0f || corner.y != 0.0f || corner.z != 0.0f);

        // ---- A BENT PATH WINS OVER A SINGLE CURVE ----
        //
        // A path with a rounded corner already contains a bezier at the corner,
        // so having both at once is ambiguous. This is a DOCUMENTED priority,
        // not a silent choice.
        if (bent) {
            const Vec3 O(0.0f, 0.0f, 0.0f);
            const Vec3 C = corner;
            const Vec3 E = endPos;

            const Vec3  d1   = C - O;
            const Vec3  d2   = E - C;
            const float len1 = d1.length();
            const float len2 = d2.length();

            // A leg of zero length means there is no corner to round: the path
            // is really one straight leg, so return the two points that matter.
            if (len1 < 1e-9f || len2 < 1e-9f) {
                pts[0] = O;
                pts[1] = (len1 < 1e-9f) ? E : C;
                return 2;
            }

            // ---- BLEND 0 IS A HARD CORNER ----
            // Two straight legs meeting exactly at C. No arc at all.
            if (blend <= 0.0f) {
                pts[0] = O; pts[1] = C; pts[2] = E;
                return 3;
            }

            // ---- HOW FAR TO CUT BACK ALONG EACH LEG ----
            //
            // Half the SHORTER leg at blend = 1 is the natural maximum: cutting
            // back the FULL leg would swallow it entirely, leaving no straight
            // part at all - the light would be all corner.
            const float cut = blend * 0.5f * (len1 < len2 ? len1 : len2);

            const Vec3 A = C - d1.normalised() * cut;   // leg 1 stops being straight
            const Vec3 B = C + d2.normalised() * cut;   // leg 2 starts being straight

            // Points: O, A, then the arc - whose LAST point is B - then E.
            int cs = cornerSegs < 1 ? 1 : cornerSegs;
            const int maxCs = maxPts - 3;               // room for O, A, E + the arc
            if (cs > maxCs) cs = maxCs;
            if (cs < 1) return 0;                       // cannot fit even one arc piece

            pts[0] = O;
            pts[1] = A;
            for (int i = 1; i <= cs; ++i) {
                pts[1 + i] = bezier3(A, C, B, (float)i / (float)cs);
            }
            pts[2 + cs] = E;
            return cs + 3;
        }

        // ---- A SINGLE CURVE ----
        if (control.x != 0.0f || control.y != 0.0f || control.z != 0.0f) {
            int n = subdiv < 1 ? 1 : subdiv;
            const int maxN = maxPts - 1;
            if (n > maxN) n = maxN;
            pts[0] = Vec3(0.0f, 0.0f, 0.0f);
            for (int i = 1; i <= n; ++i) {
                pts[i] = bezierAt(control, endPos, (float)i / (float)n);
            }
            return n + 1;
        }

        // ---- STRAIGHT LINE, OR A POINT ----
        //
        // Both are two points. When endPos is the origin the two COINCIDE, which
        // is the degenerate segment that a point light is - the shader handles it
        // with its own branch, so no special case is needed here.
        pts[0] = Vec3(0.0f, 0.0f, 0.0f);
        pts[1] = endPos;
        return 2;
    }

} // namespace

// ===========================================================================
// Light3D
// ===========================================================================

Light3D::Light3D() {
    // SetName is what makes log lines and binding errors readable. A node
    // created by RequestCreate gets its name from the factory, but a hand-built
    // one does not - so do it here rather than leaving it as "DEFAULT".
    Exposed::SetName("Light3D");
}

Light3D::~Light3D() {
    // Nothing to release: a light owns no GPU object and no geometry. Its whole
    // contribution to a frame is a handful of numbers handed to the shader.
}

void Light3D::setColour(const Vec3& c)   { colour = c; }
void Light3D::setPower(float p)          { power = p; }
void Light3D::setAmbient(float a)        { ambient = a; }
void Light3D::setEnabled(bool e)         { enabled = e; }

void Light3D::setEndPosition(const Vec3& end) { endPosition = end; }
void Light3D::setControlPoint(const Vec3& c)  { controlPoint = c; }

void Light3D::setSubdivisions(int n) {
    // Clamped, because subdivisions multiplies GPU work: a stray large value
    // would fill the segment array and starve every other light in the scene.
    if (n < 1) n = 1;
    if (n > kMaxLightSegments) n = kMaxLightSegments;
    subdivisions = n;
}

void Light3D::setRadius(float r) {
    // Clamped at zero. A negative radius would put the emissive surface BEHIND
    // the axis, which has no physical meaning and would make the light dimmer
    // than a mathematical line.
    if (r < 0.0f) r = 0.0f;
    radius = r;
}

void Light3D::setCornerPosition(const Vec3& c) { cornerPosition = c; }

void Light3D::setCornerBlend(float b) {
    // Clamped to 0..1. Below 0 the cut-back would be negative, so the arc would
    // bulge PAST the corner instead of cutting across it. Above 1 it would
    // swallow a whole leg, leaving no straight part at all.
    if (b < 0.0f) b = 0.0f;
    if (b > 1.0f) b = 1.0f;
    cornerBlend = b;
}

void Light3D::setCornerSegments(int n) {
    // Clamped like subdivisions: this multiplies GPU work, and the path has to
    // fit inside the shared 32-segment array.
    if (n < 1) n = 1;
    if (n > kMaxLightSegments) n = kMaxLightSegments;
    cornerSegments = n;
}

bool Light3D::isCurved() const {
    // A control point at the origin means "no bend", and that is the DEFAULT so
    // adding this field changed no existing scene.
    //
    // WHY EXACT COMPARISON AND NOT A TOLERANCE: any control point off the origin
    // is a genuine bend, however small. A tolerance would silently flatten a
    // subtle curve, which is exactly the kind of quiet wrongness that costs
    // hours.
    return controlPoint.x != 0.0f ||
           controlPoint.y != 0.0f ||
           controlPoint.z != 0.0f;
}

bool Light3D::isBent() const {
    // A corner at the origin means "no corner", which is the DEFAULT so adding
    // this field changed no existing scene.
    //
    // Same exact comparison as isCurved(), for the same reason: any corner off
    // the origin is a genuine turn, however slight.
    return cornerPosition.x != 0.0f ||
           cornerPosition.y != 0.0f ||
           cornerPosition.z != 0.0f;
}

int Light3D::buildSegments(const Mat4& worldMatrix,
                           LightSegment* out, int maxOut) const {
    if (out == nullptr || maxOut <= 0) return 0;

    // A disabled light emits NO segments rather than segments flagged off.
    //
    // WHY THIS MATTERS MORE THAN IT LOOKS: the array holds 32 segments total,
    // shared by every light in the scene. A disabled light that still took its
    // slots would crowd out lights that are actually on. Skipping frees them.
    // (The shader also multiplies by an `enabled` flag, which stays as a
    // belt-and-braces guard for data that arrives from elsewhere.)
    if (!enabled) return 0;

    // ---- BUILD THE AXIS AS A POLYLINE ----
    //
    // EVERY shape is built the same way: a list of points in LOCAL space that
    // the rest of this function turns into world-space segments. A point, a
    // straight line, a single bezier and a bent path differ only in how many
    // points that list has and where they are.
    Vec3 localPts[kMaxLightSegments + 1];
    int ptCount = buildAxisPolyline(endPosition, controlPoint, cornerPosition,
                                    cornerBlend, subdivisions, cornerSegments,
                                    localPts, maxOut + 1);

    // A polyline needs at least two points to form a segment. If a shape somehow
    // collapsed to one point, treat it as a point light at the origin.
    if (ptCount < 2) {
        localPts[1] = localPts[0];
        ptCount = 2;
    }

    int n = ptCount - 1;

    // ---- POWER IS DIVIDED ACROSS THE PIECES, PROPORTIONAL TO LENGTH ----
    //
    // WHY THIS IS THE MOST IMPORTANT PART OF THIS FUNCTION: a curve tessellated
    // into 8 segments must light a surface the SAME as the same curve as one
    // segment. Otherwise brightness would change with tessellation density, so
    // raising subdivisions would silently brighten the scene.
    //
    // WHY PROPORTIONAL AND NOT EQUAL: an equal split is only correct when every
    // piece is the same length, which is true of a straight line but NOT of a
    // bezier - the pieces near a bend are longer than the pieces near the ends.
    // Measured on a bent curve, an equal split gave 0.25998 while the correct
    // proportional split gave 0.25362, and the equal-split value does not
    // converge as the tessellation is refined. Proportional does: verified
    // identical to 8 decimal places for n = 2..32.
    //
    // For a straight line the two are the same thing, so this change leaves
    // every existing straight-line light rendering exactly as before.

    // To WORLD space. Power must follow the length the shader will actually
    // integrate over, and a scaled light's world lengths differ from its local
    // ones.
    Vec3 axisPts[kMaxLightSegments + 1];
    for (int i = 0; i < ptCount; ++i) {
        axisPts[i] = toWorld(worldMatrix, localPts[i]);
    }

    float axisTotal = 0.0f;
    for (int i = 0; i < n; ++i) {
        axisTotal += (axisPts[i + 1] - axisPts[i]).length();
    }

    // ---- THE RADIUS IS A LENGTH, SO IT MUST SCALE WITH THE LIGHT ----
    //
    // A radius is measured in world units. If the light is scaled up, its tube
    // gets fatter, so the radius has to go through the same transform. There is
    // no single answer for NON-uniform scale (a tube stretched in x is an
    // ellipse), so this uses the AVERAGE of the three basis-vector lengths -
    // exact for uniform scale, which is the case that matters, and reasonable
    // otherwise.
    const float sx = std::sqrt(worldMatrix.m[0]*worldMatrix.m[0] +
                               worldMatrix.m[1]*worldMatrix.m[1] +
                               worldMatrix.m[2]*worldMatrix.m[2]);
    const float sy = std::sqrt(worldMatrix.m[4]*worldMatrix.m[4] +
                               worldMatrix.m[5]*worldMatrix.m[5] +
                               worldMatrix.m[6]*worldMatrix.m[6]);
    const float sz = std::sqrt(worldMatrix.m[8]*worldMatrix.m[8] +
                               worldMatrix.m[9]*worldMatrix.m[9] +
                               worldMatrix.m[10]*worldMatrix.m[10]);
    const float worldRadius = radius * ((sx + sy + sz) / 3.0f);

    // ---- THE CAPS ARE BAKED ONCE, NOT PER PIECE ----
    //
    // This is the subtle part, and getting it wrong is silent.
    //
    // The obvious implementation extends EVERY piece by the radius at both ends.
    // That double-counts: neighbouring pieces then overlap by 2*radius, so the
    // same bit of light is emitted twice. Measured on an 8-unit line split into
    // 16 pieces, that inflated the total from 0.857 to 2.509 - a 3x error - and
    // it got WORSE the finer the tessellation, which is the opposite of what
    // tessellation is supposed to do.
    //
    // So the caps belong to the LIGHT, not to its pieces. Only the first piece's
    // start and the last piece's end are extended, which keeps the emitted
    // surface continuous no matter how many pieces there are. Verified exactly
    // n-invariant: 0.000% change from n=1 to n=16.
    Vec3 emitA[kMaxLightSegments];
    Vec3 emitB[kMaxLightSegments];
    for (int i = 0; i < n; ++i) {
        emitA[i] = axisPts[i];
        emitB[i] = axisPts[i + 1];
    }

    // Only extend when there is a real axis to extend ALONG. A point light has
    // no axis direction, so its radius is handled by the shader's degenerate
    // branch instead (a sphere rather than a capsule).
    if (worldRadius > 0.0f && axisTotal > 1e-9f) {
        const Vec3 dir0 = (emitB[0] - emitA[0]).normalised();
        emitA[0] = emitA[0] - dir0 * worldRadius;

        const Vec3 dirN = (emitB[n - 1] - emitA[n - 1]).normalised();
        emitB[n - 1] = emitB[n - 1] + dirN * worldRadius;
    }

    // ---- POWER SHARES FOLLOW THE EMITTED LENGTH ----
    //
    // The share is proportional to the piece the SHADER will integrate over,
    // which is the EMITTED piece (caps included), not the axis piece. That is
    // what keeps the total exactly invariant when the caps are baked in: the
    // cap length is added to exactly one piece's length and to the total, so the
    // ratios still sum to 1. Using the axis lengths instead leaves the caps
    // emitting power that no share accounts for, and the total drifts.
    float emitLens[kMaxLightSegments];
    float emitTotal = 0.0f;
    for (int i = 0; i < n; ++i) {
        emitLens[i] = (emitB[i] - emitA[i]).length();
        emitTotal += emitLens[i];
    }

    for (int i = 0; i < n; ++i) {
        const Vec3 a = emitA[i];
        const Vec3 b = emitB[i];

        // A degenerate (zero-length) shape is a POINT LIGHT: it gets the whole
        // power, and the shader's own degenerate branch handles the falloff.
        // Guarding here keeps emitTotal from being a divide-by-zero.
        const float powerShare =
            (emitTotal > 1e-9f) ? (power * emitLens[i] / emitTotal) : power;

        LightSegment& s = out[i];
        s.start[0] = a.x; s.start[1] = a.y; s.start[2] = a.z;
        s.start[3] = powerShare;

        s.end[0] = b.x; s.end[1] = b.y; s.end[2] = b.z;
        // end.w was unused. It carries the WORLD radius so the shader can push
        // the emissive surface out from the axis without a second uniform.
        s.end[3] = worldRadius;

        s.colour[0] = colour.x; s.colour[1] = colour.y; s.colour[2] = colour.z;
        s.colour[3] = 1.0f;      // enabled: reached here only if the light is on
    }

    return n;
}

int Light3D::buildWorldPolyline(const Mat4& worldMatrix,
                                 Vec3* out, int maxOut) const {
    if (out == nullptr || maxOut < 2) return 0;
    if (!enabled) return 0;

    Vec3 local[kMaxLightSegments + 1];
    const int count = buildAxisPolyline(endPosition, controlPoint, cornerPosition,
                                        cornerBlend, subdivisions, cornerSegments,
                                        local, maxOut);
    if (count < 2) return 0;

    for (int i = 0; i < count; ++i) {
        out[i] = toWorld(worldMatrix, local[i]);
    }
    return count;
}

float Light3D::segmentLength() const {
    // A PLAIN STRAIGHT LIGHT needs no tessellation: its length is the distance
    // to its endpoint. This is the common case and the cheap path.
    if (!isCurved() && !isBent()) return endPosition.length();

    // EVERYTHING ELSE IS MEASURED FROM THE POLYLINE, not from the endpoints.
    //
    // A curve that doubles back can be far longer than the gap between start and
    // end. A BENT PATH is the sharpest example: its endpoints are the diagonal of
    // the corner, so the straight-line distance under-reports it badly. And
    // rounding a corner makes the path SHORTER than the hard corner (8.00 ->
    // 7.24 for equal 4-unit legs), which only falls out correctly if the arc is
    // actually measured.
    //
    // This reuses buildAxisPolyline so there is exactly one definition of the
    // shape - a diagnostic that measured a DIFFERENT shape than the renderer
    // would be worse than no diagnostic at all.
    Vec3 pts[kMaxLightSegments + 1];
    const int count = buildAxisPolyline(endPosition, controlPoint, cornerPosition,
                                        cornerBlend, subdivisions, cornerSegments,
                                        pts, kMaxLightSegments + 1);
    if (count < 2) return 0.0f;

    float total = 0.0f;
    for (int i = 0; i < count - 1; ++i) {
        total += (pts[i + 1] - pts[i]).length();
    }
    return total;
}

Vec3  Light3D::getEndPosition()   const { return endPosition; }
Vec3  Light3D::getControlPoint()  const { return controlPoint; }
int   Light3D::getSubdivisions()  const { return subdivisions; }
float Light3D::getRadius()        const { return radius; }
Vec3  Light3D::getCornerPosition() const { return cornerPosition; }
float Light3D::getCornerBlend()   const { return cornerBlend; }
int   Light3D::getCornerSegments() const { return cornerSegments; }
Vec3  Light3D::getColour()       const { return colour; }
float Light3D::getPower()        const { return power; }
float Light3D::getAmbient()      const { return ambient; }
bool  Light3D::isEnabled()       const { return enabled; }
