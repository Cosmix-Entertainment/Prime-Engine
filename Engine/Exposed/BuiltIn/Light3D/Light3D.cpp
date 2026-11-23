#include "Light3D.hpp"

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

float Light3D::segmentLength() const {
    // The length of the segment from the node's origin to endPosition.
    //
    // WHY THIS EXISTS AT ALL: the shader does not need it - it works from the two
    // endpoints directly. It exists so a caller can ASK whether a light is a
    // point or a line without duplicating the arithmetic, and so the eventual
    // tessellation code has one place to divide power by segment count.
    return endPosition.length();
}

Vec3  Light3D::getEndPosition() const { return endPosition; }
Vec3  Light3D::getColour()   const { return colour; }
float Light3D::getPower()    const { return power; }
float Light3D::getAmbient()  const { return ambient; }
bool  Light3D::isEnabled()   const { return enabled; }
