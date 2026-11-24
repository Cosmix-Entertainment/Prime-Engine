
#include "Exposed/BuiltIn/Window_Exposed.hpp"

#include "Exposed/BuiltIn/Transform3D/Transform3D.hpp"
#include "Exposed/BuiltIn/Player/Player.hpp"

#include "Core/Log/Engine.hpp"

#include "Exposed/BuiltIn/Mesh/Mesh.hpp"

#include "Exposed/BuiltIn/Camera/Camera.hpp"
#include "Core/Runtime/runtime.hpp"

#include "Core/Scene/Scene.hpp"

#include <chrono>
#include <thread>
#include <cstdlib>
#include <string>

// Finds the first child of `root` of type T. Returns nullptr if none.
// A small helper because dynamic_cast scanning is about to happen three times
// and writing the loop out each time hides what main() is actually doing.
template <typename T>
static T* findRootChild() {
    for (size_t i = 0; i < GetRoot().childCount(); ++i) {
        T* found = dynamic_cast<T*>(GetRoot().getChildren()[i].get());
        if (found != nullptr) return found;
    }
    return nullptr;
}

// Moves the first root child of type T under `newParent`. Returns the moved
// node, or nullptr if it was not found.
template <typename T>
static T* moveRootChildTo(Exposed* newParent) {
    for (size_t i = 0; i < GetRoot().childCount(); ++i) {
        T* found = dynamic_cast<T*>(GetRoot().getChildren()[i].get());
        if (found == nullptr) continue;
        auto detached = found->detach();
        newParent->attach(detached);
        return found;
    }
    return nullptr;
}

int main() {
    // Bring up SDL and create the GPU device. Everything below needs it: a
    // window cannot be claimed for a device that does not exist yet.
    Engine::gInstance().EngineInit();

    // Creation order matters: the mesh needs a live GL context, so the window
    // must exist first.
    RequestCreate("TLWindow", "Main (DEBUG)");
    RequestCreate("Transform3D", "Main (DEBUG)");

    // A Mesh with real geometry, loaded through the ResourceCache.
    //
    // TWO meshes, ONE file. The second RequestCreate asks the cache for the
    // same path and gets the SAME MeshResource back - one parse, one upload,
    // one GPU buffer shared by both. That is the whole point of the cache.
    Handle meshHandle = RequestCreate("Mesh", "Main (DEBUG)");
    Handle mesh2Handle = RequestCreate("Mesh", "Main (DEBUG)");

    // A Player instead of a loose Camera.
    //
    // Player is a COMPOSITION node: it builds and owns a Camera, a Transform3D
    // and five input sensors, and drives the camera from WASD + mouse. The
    // camera is no longer created here because it belongs to the player - the
    // player IS the thing that knows how to look around.
    Handle playerHandle = RequestCreate("Player", "Main (DEBUG)");

    // A LIGHT, AS A NODE. Not a global "the sun": a thing in the world with a
    // position that can be moved, animated and deleted like anything else.
    Handle lightHandle = RequestCreate("Light3D", "Main (DEBUG)");

    // A SECOND LIGHT, so the multi-light path has something to prove.
    //
    // Before this, findLightInSubtree() returned the FIRST light it found and
    // stopped - so a second light in the tree was silently invisible. This node
    // is created unconditionally but only CONFIGURED when PRIME_TWO_LIGHTS is
    // set, so a default run is unchanged (a light with power 1 at the origin
    // would otherwise alter every existing measurement).
    Handle light2Handle = RequestCreate("Light3D", "Main (DEBUG)");

    TLWindow* window = findRootChild<TLWindow>();
    if (window == nullptr) {
        Prime::log("Main", nullptr, "No Window Found");
        return 1;
    }

    // The window points at the PLAYER'S camera.
    //
    // THE ORDERING PROBLEM, AND WHY OnReady() IS CALLED HERE
    // -----------------------------------------------------
    // OnReady() is LAZY: it runs at the first tick(), not at attach(). So at
    // this point the player has been created but has not yet built its
    // components - camera() returns nullptr, and the window ends up with no
    // camera at all.
    //
    // Verified: without this call the log says "No Player Camera Found", then
    // a moment later the player attaches its camera to a window that is not
    // pointing at it.
    //
    // Calling OnReady() explicitly is safe: it is guarded by has_readied, so
    // the first tick() will not run it a second time. A composition node needs
    // to exist before the code that wires it up can use it, and this is how.
    Player* player = static_cast<Player*>(handleTable().resolve(playerHandle));
    if (player != nullptr) {
        // Build the components NOW rather than at first tick, so this wiring
        // can see them. ready() is idempotent, so tick() will skip OnReady().
        player->ready();

        if (player->camera() != nullptr) {
            window->setCamera(player->camera());
            Prime::log("Main", nullptr, "Player Camera Attached To Window");
        } else {
            Prime::log("Main", nullptr, "Player has no camera after OnReady");
        }
    } else {
        Prime::log("Main", nullptr, "No Player Found");
    }

    // The mesh must be a child of the window, because a window draws its
    // children. Move it out of the root and onto the window.
    Mesh* mesh = static_cast<Mesh*>(handleTable().resolve(meshHandle));
    Mesh* mesh2 = static_cast<Mesh*>(handleTable().resolve(mesh2Handle));

    // READY THE MESHES BEFORE POSITIONING THEM.
    //
    // This was a real bug with a very confusing symptom. OnReady() is LAZY - it
    // runs at the first tick(), not at construction - and it is what creates the
    // Transform3D component. So calling setPosition() before any tick() hit
    // `if (Transform3D* t = transform())` with a null handle and did NOTHING,
    // silently. Both cubes therefore stayed at the origin, the model matrix was
    // identity, and because the shader measured lighting in world space every
    // mesh computed as if it sat at 0,0,0 - which made the light look GLUED TO
    // EACH CUBE, with every cube getting its own private copy of it.
    //
    // ready() is public and idempotent: it sets has_readied and calls OnReady()
    // once, so the later tick() skips it. A node that is about to be positioned
    // must be readied first.
    if (mesh != nullptr)  mesh->ready();
    if (mesh2 != nullptr) mesh2->ready();


    // Load the same cube into both. The cache means the second load is free.
    Prime::FileSystem::Path cubePath("Assets/cube.obj");
    if (mesh != nullptr && mesh->load(cubePath)) {
        // Positions are chosen so the two cubes sit at DIFFERENT distances from
        // the light. That matters: with one light in world space the two must
        // shade differently, and the per-mesh brightness probe in the frame loop
        // checks exactly that. If both reported the same value, lighting would
        // still be measuring model space and each mesh would have its own
        // private copy of the light - the bug this replaced.
        mesh->setPosition(Vec3(-2.0f, 0.0f, 0.0f));
        // A fast spin so the composed child position visibly orbits the parent.
        // PRIME_FREEZE=1 stops all animation so two captures differ ONLY by the
        // gizmo - otherwise the rotating cubes change hundreds of pixels too and
        // the comparison is meaningless.
        mesh->setSpin(getenv("PRIME_FREEZE") ? Vec3(0,0,0) : Vec3(0.0f, 2.09f, 0.0f));
        Prime::log("Main", nullptr, "Mesh 1 Loaded And Spinning");
    }
    if (mesh2 != nullptr && mesh2->load(cubePath)) {
        // CULLING PROBE: put this cube far behind the camera. It must be
        // reported CULLED while cube 1 (in front) is still DRAWN. If both are
        // drawn, culling is not working; if both are culled, the test is wrong.
        mesh2->setPosition(Vec3(2.0f, 0.0f, 0.0f));

        // PRIME_LINE_TEST puts cube 2 at the FAR END of the light segment
        // (world x ~ +6). The prediction says the point light there is 24.9x
        // dimmer than at the segment's start, while the line light is equally
        // bright along its whole length. So in line mode cube 2 must be MUCH
        // brighter than in point mode - that is the measurable signature.
        if (getenv("PRIME_LINE_TEST")) mesh2->setPosition(Vec3(6.0f, 0.0f, 0.0f));
        if (getenv("PRIME_CULL_TEST")) mesh2->setPosition(Vec3(2.0f, 0.0f, 50.0f));
        mesh2->setSpin(getenv("PRIME_FREEZE") ? Vec3(0,0,0) : Vec3(0.0f, -2.09f, 0.0f));
        Prime::log("Main", nullptr, "Mesh 2 Loaded And Spinning");
    }

    // Prove the sharing: both meshes must point at the SAME resource object.
    if (mesh != nullptr && mesh2 != nullptr) {
        Prime::log("Main", nullptr,
            "Shared resource: %s (mesh1=%p mesh2=%p, cached=%zu)",
            (mesh->meshResource() == mesh2->meshResource()) ? "YES" : "NO",
            (void*)mesh->meshResource(), (void*)mesh2->meshResource(),
            Prime::resourceCache().size());
    }

    // PRIME_NO_PREPASS IS A NO-OP NOW, AND SAYS SO.
    //
    // Step 4 left the Dawn path with ONE colour+depth pass, so there is no
    // prepass to switch off. The flag and the env var are kept because a prepass
    // is a planned optimisation and this is where it will be enabled - but a
    // switch that logs "PREPASS OFF" when nothing changed would be a lie, and
    // lies in logs cost hours.
    if (const char* e = getenv("PRIME_NO_PREPASS")) {
        (void)e;
        Prime::log("Main", nullptr,
            "PRIME_NO_PREPASS set, but the Dawn path has no prepass to disable");
    }

    // Configure the light. Above and in front of the cubes, slightly off-centre
    // so the two cubes are lit differently - which is what proves the light's
    // POSITION is being used rather than a constant.
    Light3D* light = static_cast<Light3D*>(handleTable().resolve(lightHandle));
    if (light != nullptr) {
        // READY THE LIGHT BEFORE POSITIONING IT.
        //
        // Exactly the same trap the meshes hit: OnReady() is LAZY, and it is what
        // creates the Transform3D component. setPosition() before it silently
        // does nothing, because there is no transform to write to.
        //
        // This is the THIRD time this bug has appeared (meshes, then the light
        // again once its position moved into the transform). The pattern is worth
        // remembering: a node that is about to be positioned must be readied
        // first.
        light->ready();
        // A/B test: read position/power from the environment so the SAME binary
        // can prove the light's numbers actually reach the shader.
        float lx = -1.0f, ly = 2.5f, lz = 1.5f, lp = 6.0f;
        if (const char* e = getenv("PRIME_LIGHT_FAR")) { lx = 40.0f; ly = 40.0f; lz = 40.0f; lp = 1.0f; }
        light->setPosition(Vec3(lx, ly, lz));

        // ---- LINE LIGHT A/B ----
        //
        // PRIME_LINE_LIGHT=1 stretches the light into a segment along X, from
        // -4 to +4 at the light's own height. That needs NO shader change: the
        // fragment shader already finds the nearest point on a segment (a,b).
        //
        // WHAT TO EXPECT, computed from the shader's own maths before running:
        // a point light at (-1, 2.5, 1.5) gives 0.2049 / 0.5123 / 0.0774 at
        // x = -4 / 0 / +4 on a floor - a hard falloff sideways. The same light
        // stretched into a line gives 0.6053 at ALL THREE, because the nearest
        // point on the segment follows the fragment. An even strip of light is
        // exactly what a line light is for.
        if (getenv("PRIME_LINE_LIGHT")) {
            light->setEndPosition(Vec3(8.0f, 0.0f, 0.0f));   // local offset from -4 to +4
            Prime::log("Main", nullptr, "LINE LIGHT: segment length %.1f", light->segmentLength());
        }

        // ---- TUBE RADIUS A/B ----
        //
        // PRIME_LIGHT_RADIUS=<r> gives the light a thickness. A zero-width line
        // has a singularity on its axis and is genuinely dimmer at its ends;
        // a tube of radius r has a real surface r away from the axis and caps
        // that soften the ends.
        //
        // Measured on this light before implementing: spread 1.38x at r=0,
        // 1.24x at r=0.5, 1.10x at r=1.0.
        if (const char* e = getenv("PRIME_LIGHT_RADIUS")) {
            float r = (float)std::atof(e);
            light->setRadius(r);
            Prime::log("Main", nullptr, "RADIUS: %.2f (world units)", light->getRadius());
        }

        light->setColour(Vec3(1.0f, 0.85f, 0.6f));   // warm
        light->setPower(lp);
        light->setAmbient(0.10f);
        Prime::log("Main", nullptr, "Light At (%.1f, %.1f, %.1f), Power %.1f", lx, ly, lz, lp);
    }

    // ---- THE SECOND LIGHT ----
    //
    // OFF BY DEFAULT, and that matters more than it looks.
    //
    // Light3D defaults to enabled = true and power = 1.0, so a second light left
    // unconfigured would sit at the origin and silently brighten every existing
    // measurement. Disabling it keeps a default run byte-identical to before,
    // which is the only thing that makes the old numbers usable as a baseline.
    Light3D* light2 = static_cast<Light3D*>(handleTable().resolve(light2Handle));
    if (light2 != nullptr) {
        // Same lazy-OnReady trap as above: without this there is no Transform3D
        // and setPosition() would do nothing.
        light2->ready();
        light2->setEnabled(false);

        if (getenv("PRIME_TWO_LIGHTS")) {
            // A COOL light on the opposite side, so the two are distinguishable
            // by colour as well as position. If the render only ever showed one
            // light, both cubes would look warm - the hue is the second check.
            light2->setPosition(Vec3(3.0f, 2.5f, 1.5f));
            light2->setColour(Vec3(0.45f, 0.65f, 1.0f));   // cool blue
            light2->setPower(6.0f);
            light2->setAmbient(0.10f);
            light2->setEnabled(true);
            Prime::log("Main", nullptr, "SECOND light at (3.0, 2.5, 1.5), cool, power 6.0");
        }
    }

    // ---- CURVED LIGHT SWITCH ----
    //
    // PRIME_CURVE_LIGHT=1 turns the FIRST light into a quadratic bezier: it
    // starts at the node, a control point pulls it up and out, and it ends 8
    // units along X.
    //
    // The CPU tessellates that into `subdivisions` straight segments, so the
    // shader still only ever sees segments - there is no curve code in the
    // shader at all. Power is divided across the pieces, so an 8-segment curve
    // is exactly as bright as the same curve as one segment.
    if (getenv("PRIME_CURVE_LIGHT") && light != nullptr) {
        // PRIME_CURVE_FLAT makes the control point sit exactly ON the straight
        // line from start to end. The "curve" is then geometrically a straight
        // segment at every subdivision count, which isolates POWER DIVISION from
        // SHAPE.
        //
        // WHY THIS MATTERS: my first attempt varied the subdivision count on a
        // BENT curve and saw brightness fall 80.0 -> 39.0 as n grew. That is not
        // a power bug - it is the shape converging. n=1 draws a straight CHORD,
        // while n=32 draws the real arc, so the two are lighting different
        // shapes. Comparing them proves nothing about the division.
        //
        // With a flat control point the shape is identical for every n, so any
        // difference left is the division's fault.
        const bool flat = getenv("PRIME_CURVE_FLAT") != nullptr;
        light->setControlPoint(flat ? Vec3(4.0f, 0.0f, 0.0f)   // on the chord
                                    : Vec3(4.0f, 5.0f, 0.0f)); // bent upward
        light->setEndPosition(Vec3(8.0f, 0.0f, 0.0f));

        int subdiv = 8;
        if (const char* e = getenv("PRIME_CURVE_SUBDIV")) {
            subdiv = std::atoi(e);
        }
        light->setSubdivisions(subdiv);

        Prime::log("Main", nullptr,
            "CURVE LIGHT: %d segments, arc length %.2f, %s",
            light->getSubdivisions(), light->segmentLength(),
            flat ? "FLAT (shape fixed, testing power division)"
                 : "BENT (shape changes with n)");
    }

    // ---- THE BENT PATH: along X, then up Z, with a rounded corner ----
    //
    // PRIME_BENT_LIGHT=1 builds exactly the shape that a single bezier CANNOT:
    // a straight leg along X, a corner, then a straight leg along Z. A quadratic
    // bezier curves along its WHOLE length, so it can never be straight-then-
    // straight. A path with a rounded corner is the right shape for that.
    //
    // PRIME_BENT_BLEND sets the blend coefficient: 0 = hard right angle,
    // 1 = fully rounded, anything between = partially rounded. This is the
    // "blend between a full bezier and a completely hard stop-and-start" knob.
    //
    // WHAT TO EXPECT from the geometry alone (verified in Python before writing
    // this):
    //   blend 0.0  -> 3 points, arc 8.00 (two 4-unit legs, sharp corner)
    //   blend 0.5  -> arc 7.62
    //   blend 1.0  -> arc 7.24
    // Rounding makes the path SHORTER because the arc cuts ACROSS the corner.
    if (getenv("PRIME_BENT_LIGHT") && light != nullptr) {
        // Along +X for 4 units, then along +Z for 4 units. The engine is Y-up,
        // so "up" in the sense of leaving the floor means Z here - this is the
        // bend you asked for, in the plane the floor lies in, which is what
        // makes it visible from the camera.
        light->setCornerPosition(Vec3(4.0f, 0.0f, 0.0f));
        light->setEndPosition(Vec3(4.0f, 0.0f, 4.0f));

        float blend = 1.0f;
        if (const char* e = getenv("PRIME_BENT_BLEND")) blend = (float)std::atof(e);
        light->setCornerBlend(blend);

        int cs = 8;
        if (const char* e = getenv("PRIME_BENT_SEGS")) cs = std::atoi(e);
        light->setCornerSegments(cs);

        Prime::log("Main", nullptr,
            "BENT LIGHT: corner (4,0,0), end (4,0,4), blend %.2f, %d corner segments, arc %.3f",
            light->getCornerBlend(), light->getCornerSegments(),
            light->segmentLength());
    }

    // ---- REAL-PATH GIZMO SWITCH ----
    //
    // Set BEFORE the loop, so it applies from the first frame. Doing it inside
    // the frame==20 probe meant a screenshot taken at 5 seconds still showed the
    // gizmo, so an on/off comparison captured identical images - a measurement
    // bug, not a rendering bug.
    if (getenv("PRIME_NO_GIZMO")) {
        window->setGizmosEnabled(false);
        Prime::log("Main", nullptr, "gizmos DISABLED for the whole run");
    }

    // A window draws its children, so BOTH meshes must be moved onto it.
    //
    // The helper returns the FIRST match, so calling it twice would move the
    // same mesh twice and leave the other at the root. This was a real bug: the
    // second mesh stayed a root child, was drawn by the ROOT walk instead of the
    // window's, and so never had its depth flag flipped for the prepass - it
    // bound the colour pipeline into the depth pass and drew nothing.
    //
    // Moving by handle is unambiguous: each mesh is moved exactly once.
    if (mesh != nullptr)  { auto d = mesh->detach();  if (d) window->attach(d); }
    if (mesh2 != nullptr) { auto d = mesh2->detach(); if (d) window->attach(d); }

    // The light must be in the window's subtree too, or the window's walk will
    // never find it and every mesh will shade with "no light".
    // ---- A LIGHT PARENTED TO A MOVING NODE ----
    //
    // This is what the unification buys, and it was IMPOSSIBLE before: a light
    // used to carry its own `position` field with no transform, so it could not
    // follow anything. Now it owns a Transform3D like every other visual node,
    // so parenting it under a spinning mesh makes it orbit with that mesh.
    //
    // PRIME_LIGHT_PARENTED=1 puts the light under mesh1 (which spins). The
    // light's LOCAL position stays fixed; its WORLD position sweeps a circle.
    if (light != nullptr) {
        if (getenv("PRIME_LIGHT_PARENTED") && mesh != nullptr) {
            auto d = light->detach();
            if (d) mesh->attach(d);
            // OFFSET OFF THE Y AXIS, deliberately.
            //
            // (0,3,0) sits ON mesh1's rotation axis, so spinning the mesh leaves
            // it exactly where it was - correct maths, useless test. A point on
            // the axis of rotation does not move. Offsetting it in X puts it on
            // a circle of radius 2 that the spin carries around.
            light->setPosition(Vec3(2.0f, 3.0f, 0.0f));   // local, off-axis
            Prime::log("Main", nullptr,
                "PARENTED: light is a child of mesh1, local (2,3,0)");
        } else {
            auto d = light->detach(); if (d) window->attach(d);
        }
    }

    // THE SECOND LIGHT MUST BE IN THE WINDOW'S SUBTREE TOO.
    //
    // This is the bug that made the first two-light run report IDENTICAL numbers
    // to the baseline: the light was configured but left at the root, and
    // collectLights() only walks the WINDOW's subtree. An unattached light is
    // simply not in the scene as far as the renderer is concerned - no error,
    // just a light that lights nothing.
    //
    // The FIRST light had the same requirement (see above); adding a second one
    // meant remembering it again. Worth noting: every visual node has to be
    // attached somewhere for the walk to find it.
    if (light2 != nullptr) {
        auto d = light2->detach(); if (d) window->attach(d);
    }

    // ---- PARENT->CHILD COMPOSITION TEST ----
    //
    // Attach mesh2 UNDER mesh1 instead of under the window. Then mesh2's local
    // position is measured from mesh1, and it must follow mesh1 as it spins.
    //
    // mesh1 sits at (-2,0,0); mesh2's local (2,0,0) puts it at WORLD (0,0,0).
    // That is a position neither of them occupies on its own, which is exactly
    // what proves composition is happening rather than both being placed
    // independently.
    if (mesh != nullptr && mesh2 != nullptr && !getenv("PRIME_NO_COMPOSE")) {
        auto d = mesh2->detach();
        if (d) mesh->attach(d);

        // Parent at the ORIGIN and the camera pulled back, so the child's whole
        // orbit stays in frame. At the old framing the child swept within ~3
        // units of the lens at its closest point and left the screen, which
        // made the demo look broken when the maths was fine.
        mesh->setPosition(Vec3(0.0f, 0.0f, 0.0f));

        // ORBIT RADIUS 4, NOT 2.
        //
        // cube.obj spans -1..1 on every axis, so each cube is 2 units across and
        // has a HALF-WIDTH of 1. An orbit radius of 2 puts the two CENTRES 2
        // apart, which is exactly 1 + 1 - so the cubes TOUCH at every point of
        // the orbit and read as one merged blob rather than two objects circling
        // each other. The maths was correct; the radius was simply too small for
        // the geometry.
        //
        // Radius 4 leaves a 2-unit gap between their surfaces at all times.
        mesh2->setPosition(Vec3(4.0f, 0.0f, 0.0f));   // local, relative to mesh1

        // ---- THE CAMERA IS THE REASON IT DID NOT LOOK LIKE AN ORBIT ----
        //
        // The child genuinely circles the parent in the XZ plane. But the player
        // camera sits at EYE HEIGHT (2.6 units up) looking almost level, so that
        // circle is seen EDGE-ON and projects to a nearly straight horizontal
        // line. Measured: at eye (0, 2.6, 12) the orbit covers 1.162 across the
        // screen but only 0.266 vertically - a flat line, not a circle.
        //
        // Raised to (0, 10, 12) the same circle covers 0.887 x 0.591 and reads
        // as a proper ellipse. Nothing about the composition maths changes; only
        // the viewpoint does.
        //
        // Set on the CAMERA directly rather than through Player, because Player
        // recomputes eye and target from its own transform and yaw/pitch every
        // frame - so a camera set here would be overwritten.
        // Set the PLAYER'S TRANSFORM, not the camera directly.
        //
        // Player::update() calls updateCamera() every frame, which rebuilds the
        // camera's eye and target from this transform plus yaw/pitch. So a
        // camera set here would be overwritten on the very next frame. The
        // transform is the thing updateCamera() actually reads.
        //
        // Eye = transform.position + (0, 1.6, 0), so 8.4 here gives eye height
        // 10.0 - looking down at the orbit from above instead of along it.
        // Aim the camera DOWN at the orbit.
        //
        // Feet at (0, 8.4, 12) puts the eye at (0, 10, 12). From there the
        // direction to the origin is (0, -0.640, -0.768), which works out to
        // yaw 0 and pitch -0.6947 rad (-39.8 deg). Verified by reconstructing
        // the forward vector from those angles and comparing to the target
        // direction - it matches exactly.
        //
        // Without the pitch the camera looks straight down -Z at the horizon and
        // the cubes are not in frame at all (PIXELS 0).
        // Feet at (0, 12.4, 14) puts the eye at (0, 14, 14). From there the
        // direction to the origin is (0, -14, -14) normalised, i.e. 45 degrees
        // down - so pitch is -PI/4.
        //
        // WHY THIS HEIGHT: the orbit is a circle in the XZ plane. Seen from a
        // camera level with that plane it projects to a FLAT LINE (measured:
        // 1.162 wide, 0.266 tall - it looked like the cube sliding sideways).
        // Seen from 45 degrees above it projects to a near-circle (0.707 wide,
        // 0.505 tall, ratio 0.71). The maths was never wrong; the viewpoint was.
        if (player != nullptr) {
            if (Transform3D* pt = player->transform()) {
                pt->position = Vec3(0.0f, 12.4f, 14.0f);
            }
            player->setPitch(-0.7853982f);   // -PI/4, a 45 degree look-down
        }
        Prime::log("Main", nullptr, "COMPOSE camera at 45 degrees above the orbit, looking at origin");
        Prime::log("Main", nullptr,
            "COMPOSE: mesh2 orbits mesh1 at the origin, radius 4");
    }


    // ---- SCENE ROUND-TRIP TEST ----
    //
    // PRIME_SCENE_TEST=1 saves the window's subtree, loads it into a fresh
    // container, then SAVES THE LOADED COPY AGAIN and compares the two texts.
    //
    // WHY COMPARE THE WHOLE TEXT AND NOT ONE FIELD: the first version of this
    // test compared a single mesh position - and both the original and the copy
    // were at (0,0,0), so "MATCH" proved nothing at all. Re-serialising the
    // loaded tree and diffing the ENTIRE text proves every field survived, and
    // it fails on the first line that differs instead of quietly agreeing.
    //
    // WHY A FRESH CONTAINER: loading under the window would mix the copy in with
    // the originals, so the second serialise would contain everything twice and
    // the comparison would be meaningless.
    if (getenv("PRIME_SCENE_TEST") && window != nullptr) {
        const std::string original = Prime::Scene::serialiseScene(window);

        Handle containerHandle = RequestCreate("Transform3D", "scene test container");
        Exposed* container = handleTable().resolve(containerHandle);

        if (container != nullptr) {
            const int created = Prime::Scene::deserialiseScene(original, container);
            const std::string reloaded = Prime::Scene::serialiseScene(container);

            Prime::log("Main", nullptr,
                "SCENE: %d nodes created, container has %zu children",
                created, container->childCount());

            // THE COMPONENT CHECK: exactly ONE transform per loaded node.
            //
            // This is the trap the loader was written to avoid. OnReady() creates
            // a Transform3D automatically, so a loader that also recreated the
            // saved one would leave TWO - and the saved position would be
            // silently ignored, which looks like "the scene did not load".
            for (const auto& child : container->getChildren()) {
                if (child == nullptr) continue;
                int transforms = 0;
                for (const auto& sub : child->getChildren()) {
                    if (sub == nullptr) continue;
                    const char* t = handleTable().typeNameOf(sub->getHandle());
                    if (t != nullptr && std::string(t) == "Transform3D") ++transforms;
                }
                Prime::log("Main", nullptr,
                    "SCENE: node '%s' has %d transform component(s) %s",
                    child->GetName().c_str(), transforms,
                    transforms == 1 ? "OK" : "WRONG");
            }

            // THE ROUND-TRIP CHECK.
            if (original == reloaded) {
                Prime::log("Main", nullptr,
                    "SCENE ROUND-TRIP: IDENTICAL (%zu bytes)", original.size());
            }
            else {
                Prime::log("Main", nullptr,
                    "SCENE ROUND-TRIP: DIFFERS - original %zu bytes, reloaded %zu",
                    original.size(), reloaded.size());
                Prime::log("Main", nullptr, "ORIGINAL:\n%s", original.c_str());
                Prime::log("Main", nullptr, "RELOADED:\n%s", reloaded.c_str());
            }
        }
    }

    // The frame loop. SDL events are pumped inside TLWindow::update(), which
    // runs as part of Update() - so there is no separate pump here. That is a
    // real simplification: the Wayland version had to hand-pump the display
    // before every Update() or eglSwapBuffers would block.
    // Frame counter for the pixel proof. Sampling a whole row (not one centre
    // pixel) is the honest test: a triangle covers the centre in almost every
    // camera position, so a single-pixel check passes even when nothing drew.
    int frame = 0;
    while (PRuntimeInfo::EngineRunning) {
        Update();
        ++frame;

        // Read pixels back a few times, not every frame - the readback stalls
        // the GPU, and it would distort the frame rate being measured.
        if ((frame == 20 || frame == 60) && !getenv("PRIME_NO_PROBE")) {
            // PROBE: each cube's own average brightness. If the two cubes report
            // the SAME average, lighting is still measuring model space and each
            // mesh has a private copy of the light. If they differ, world space
            // is being used and one light genuinely lights both differently.
            if (mesh != nullptr) {
                Prime::log("Main", nullptr, "Mesh 1 mean brightness %.1f",
                    window->debugMeanBrightnessOf(mesh));
            }
            if (mesh2 != nullptr) {
                Prime::log("Main", nullptr, "Mesh 2 mean brightness %.1f",
                    window->debugMeanBrightnessOf(mesh2));
            }

            // WHERE ON SCREEN IS EACH CUBE? This is the answer to "does it look
            // right?" - two screen positions measured, not guessed from a
            // screenshot. A stationary parent shows a nearly constant centre; an
            // orbiting child shows a centre that sweeps across the screen.
            if (mesh != nullptr) {
                float a,b,c,d;
                if (window->debugScreenBoundsOf(mesh, a,b,c,d)) {
                    Prime::log("Main", nullptr, "Mesh 1 screen centre x=%+.2f y=%+.2f",
                        (a+b)*0.5f, (c+d)*0.5f);
                }
            }

            // ---- GIZMO A/B ----
            //
            // The gizmo is drawn LAST, into the colour pass, so the readback
            // helpers - which render each node in isolation - will NOT contain
            // it. To prove it is on screen, compare the window's OWN final
            // framebuffer pixel count with gizmos on and off. A gizmo adds
            // pixels that were previously background.
            // ---- THE GIZMO PROOF ----
            //
            // Render the FULL frame twice, once with the gizmo and once without,
            // and compare. The difference is exactly the pixels the gizmo
            // occupies. Anything else (the meshes, the background) is identical
            // between the two runs, so any difference must be the gizmo.
            int gizmoShades = 0;
            int withGizmo = window->debugCountFramePixels(true,  &gizmoShades);
            int without   = window->debugCountFramePixels(false, nullptr);
            Prime::log("Main", nullptr,
                "GIZMO: with=%d without=%d difference=%d (distinct brightness %d)",
                withGizmo, without, withGizmo - without, gizmoShades);

            // Real-path toggle: PRIME_NO_GIZMO=1 turns the gizmo off in the
            // ACTUAL window, so a screenshot of the presented frame can be
            // compared with and without it. The readback above proves the
            // pipeline draws; this proves it reaches the SCREEN.


            int drawn = window->debugCountDrawnPixels();
            int shades = window->debugCountDistinctBrightness();
            Prime::log("Main", nullptr,
                "Frame %d: PIXELS %d, distinct brightness values %d",
                frame, drawn, shades);

        }

        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    RegistryShutdown();

    // The tree is destroyed by RegistryShutdown above; only after that is it
    // safe to tear down the GPU device and SDL itself. EngineShutdown() is the
    // mirror of EngineInit(), so init and teardown live in one place.
    Engine::gInstance().EngineShutdown();
    return 0;
}
