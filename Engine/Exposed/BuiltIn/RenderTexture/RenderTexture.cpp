
#include "RenderTexture.hpp"

// For the target itself. The node never touches a texture - only the id.
#include "../../../Core/Atmosphere/Atmosphere.hpp"

RenderTexture::RenderTexture() {
    name = "RenderTexture";
}

RenderTexture::~RenderTexture() {
    // Free the target before the node goes. DestroyTarget waits the queue idle
    // and frees the planes, so a frame still in flight cannot read freed memory.
    if (targetId != 0) {
        Prime::Atmosphere::C::gI().DestroyTarget(targetId);
        targetId = 0;
    }
}

// Makes the target if it does not exist yet, and returns the id. 0 on failure.
//
// WHY THIS IS ALSO CALLED FROM GetTarget(): the owner usually writes the fields
// and then asks for the id in the SAME breath, long before any Process() has run
// - main does exactly that. If GetTarget only read the field it would hand back
// 0, the window would be pointed at its own target, and the RenderTexture would
// never be rendered into. Creating here means the first GetTarget is already
// correct, and Process keeps it in step afterwards.
uint64_t RenderTexture::GetTarget() {
    if (targetId == 0 && width > 0 && height > 0) {
        targetId = Prime::Atmosphere::C::gI().CreateTarget(
            (uint32_t)width, (uint32_t)height, r, g, b);
        if (targetId == 0) {
            Prime::OS::IO::O::log("RenderTexture", "GetTarget", "CreateTarget failed %dx%d", width, height);
        }
    }
    return targetId;
}

// Pushes the fields into the target every frame.
//
// WHY HERE AND NOT OnReady: OnReady runs inside Kinetic::Create, BEFORE whoever
// created this node has written width/height/r/g/b - a target made there keeps
// the defaults forever while GetProperty reads the new values back. That is the
// reflection-bypasses-setters bug Transform3D and Viewpoint both hit. Process
// runs every frame, after the writes, so a size change re-makes the planes.
void RenderTexture::Process() {
    // GetTarget covers the "created but never asked for the id" case, so this
    // path works whether or not anyone ever calls GetTarget.
    if (GetTarget() == 0) return;
    Prime::Atmosphere::C::gI().ConfigureTarget(
        targetId, (uint32_t)width, (uint32_t)height, r, g, b);
}
