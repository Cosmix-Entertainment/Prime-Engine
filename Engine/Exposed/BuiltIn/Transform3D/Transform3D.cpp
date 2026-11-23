#include "Transform3D.hpp"

#include <cmath>

Transform3D::Transform3D() {
    SetName("Transform3D");
}

Transform3D::~Transform3D() {
    TriggerCall("deleted");
}

void Transform3D::update() {
    // DELIBERATELY EMPTY, and it will stay that way.
    //
    // The obvious idea is "a transform should propagate its parent's world
    // matrix into its children". It cannot, for three reasons:
    //
    //   1. A Transform3D does not know its owner's ancestor chain. Its parent is
    //      the node that OWNS it (a Mesh), and that node's parent is whatever
    //      contains the Mesh. The component sees neither.
    //
    //   2. tick() walks TOP-DOWN, parent before child. So when this update()
    //      runs, the parent's world matrix has not been computed yet this frame -
    //      it would use LAST FRAME's value, giving every transform a one-frame
    //      lag. Composition exists precisely so a child follows its parent in the
    //      SAME frame.
    //
    //   3. draw() also walks top-down, AND it is where the matrix is needed.
    //
    // So composition lives in VisualInstance3D::worldMatrix(), which travels
    // down the tree in the FrameContext. This function is left empty on purpose
    // rather than deleted, because update() is the lifecycle hook and a future
    // transform might legitimately animate itself here.
}

Mat4 Transform3D::matrix() const {
    // translate * rotate * scale.
    //
    // WHY THAT ORDER: applied right-to-left to a column vector, this scales the
    // object first, then turns it, then moves it. Swap translate and rotate and
    // the rotation would also rotate the translation - the object would orbit
    // its own origin instead of turning in place.
    Mat4 rx, ry, rz;
    float cx = std::cos(rotation.x), sx = std::sin(rotation.x);
    float cy = std::cos(rotation.y), sy = std::sin(rotation.y);
    float cz = std::cos(rotation.z), sz = std::sin(rotation.z);

    rx.at(1,1) = cx; rx.at(1,2) = -sx;
    rx.at(2,1) = sx; rx.at(2,2) =  cx;

    ry.at(0,0) =  cy; ry.at(0,2) = sy;
    ry.at(2,0) = -sy; ry.at(2,2) = cy;

    rz.at(0,0) = cz; rz.at(0,1) = -sz;
    rz.at(1,0) = sz; rz.at(1,1) =  cz;

    return Mat4::translation(position) * (rz * (ry * rx)) * Mat4::scale(scaleFactor);
}

Mat4 Transform3D::worldMatrix(const Mat4* parentWorld) const {
    Mat4 local = matrix();

    // No ancestor means no change - the local matrix IS the world matrix. This
    // is why a top-level node behaves identically to before composition existed.
    if (parentWorld == nullptr) return local;

    // parentWorld * local, in that order. Reversed, the parent would rotate
    // about the CHILD's origin.
    return (*parentWorld) * local;
}
