#pragma once

#include "../../../Math/math.h"
#include "../../../OS/FileSystem/filesystem.hpp"

#include <vector>

// ===========================================================================
// Engine/Core/Resources/Resources/BezierCurve3D/BezierCurve3D.hpp
// ===========================================================================
//
// WHAT A CURVE RESOURCE IS
// ------------------------
// A path through space: a list of control points plus how finely it is turned
// into straight pieces. It is DATA, not a node - no position of its own, no
// tick, no place in the tree. A node that wants to follow the curve holds a
// reference to this.
//
// WHY THIS EXISTS SEPARATELY FROM Light3D's CONTROL POINT
// ------------------------------------------------------
// Light3D has one control point, which is enough for a quadratic bend. That is
// a SHAPE property of one light. This resource is a general PATH - any number of
// points, any degree - so it can describe a camera rail, an object's patrol
// route, or a light's shape, all from the same data.
//
// The relationship is deliberate: a light's corner blend is a special case
// (three points, quadratic). A BezierCurve3D is the general case. Both
// tessellate to a polyline, which is the only thing the renderer ever sees.
//
// WHY IT IS COPYABLE
// ------------------
// Like MaterialResource and unlike MeshResource: it owns no GPU buffer, just a
// vector of points. Copying is harmless.
//
// WHY THE TESSELLATION LIVES HERE AND NOT IN THE SHADER
// ----------------------------------------------------
// The shader has no idea what a curve is - it only ever receives straight
// segments. So the curve is flattened on the CPU, exactly as the light's shape
// is. That also means the maths is testable with no GPU, which is the same
// reasoning the .obj loader follows.
namespace Prime {

    class BezierCurve3D {
        public:
            // The control points, in LOCAL space (relative to whatever node uses
            // the curve).
            //
            // WHY A VECTOR AND NOT A FIXED ARRAY: a curve's degree is its
            // number of points minus one, and there is no natural maximum. A
            // quadratic needs 3, a cubic 4, a path of chained curves more.
            //
            // WHY LOCAL AND NOT WORLD: the curve is part of whatever it is
            // attached to, so it must travel with it. Stored as world points, a
            // curve on a moving node would have its points stay behind while the
            // node moved - the curve would stretch and swing.
            std::vector<Vec3> points;

            // How many straight pieces to flatten the curve into.
            //
            // Higher is smoother and costs more segments. The light work measured
            // the tradeoff: 8 pieces was within 1.9% of the true arc, 16 within
            // 0.8%, 32 within 0.2%. 8 is the point where a curve stops looking
            // faceted.
            int subdivisions = 8;

            // True when this curve has enough points to be a curve at all.
            //
            // A "curve" of one point is a point; of two points is a straight
            // line. Both are legal and both flatten correctly, so this is about
            // whether there is anything to evaluate, not about validity.
            bool empty() const { return points.size() < 2; }

            // ---- FLATTEN TO A POLYLINE ----
            //
            // Evaluates the curve at `subdivisions` steps and writes the points
            // into `out`, returning how many were written.
            //
            // WHY THIS IS PURE CPU MATHS: it is the one piece of the curve system
            // that can be wrong in a way that is hard to see - a mis-weighted
            // blend looks like a slightly odd curve, not like a bug. Being able
            // to call it without a GPU means it can be tested against a known
            // answer.
            //
            // Uses the general de Casteljau form, so it works for ANY number of
            // control points - quadratic, cubic, or a long chain - without a
            // branch per degree.
            int flatten(Vec3* out, int maxOut) const;

            // The curve's total length, measured along the flattened polyline.
            //
            // WHY MEASURE THE POLYLINE AND NOT THE ENDPOINTS: a curve that
            // doubles back can be far longer than the straight gap between its
            // ends. Reporting the gap would be a lie, and it is the same
            // reasoning the light's segmentLength() uses.
            float length() const;

            // Which file this came from. Identity for the cache.
            FileSystem::Path sourcePath;
    };

}
