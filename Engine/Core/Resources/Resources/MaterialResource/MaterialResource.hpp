#pragma once

#include "../../../Math/math.h"
#include "../../../OS/FileSystem/filesystem.hpp"

// ===========================================================================
// Engine/Core/Resources/Resources/MaterialResource/MaterialResource.hpp
// ===========================================================================
//
// WHAT A MATERIAL IS
// ------------------
// The numbers that describe a SURFACE, as opposed to the shape of it. A mesh
// resource answers "what does this look like geometrically"; a material answers
// "what is it made of, and how does it respond to light and sound".
//
// WHY THIS IS THE RIGHT PLACE FOR IOR AND ACOUSTICS
// -------------------------------------------------
// The renderer currently hardcodes one albedo for every surface:
//
//     float3 albedo = float3(0.85, 0.85, 0.90);   // in triangle.slang
//
// That comment in the shader says "a real material system will replace this".
// This is that replacement. It also carries the two properties the G-Buffer is
// planned to hold, so they exist as data BEFORE the G-Buffer can store them -
// which means a material file written today does not have to change later.
//
// WHY PLAIN DATA AND NOT AN EXPOSED NODE
// --------------------------------------
// A material is NOT a thing in the world: it has no position, it does not tick,
// it is not in the scene tree. It is data that nodes REFERENCE. Making it an
// Exposed would give it a handle, a name and a parent - none of which mean
// anything for a surface description.
//
// WHY IT IS COPYABLE, UNLIKE MeshResource
// ---------------------------------------
// A mesh resource owns a GPU buffer, so two copies would both try to release
// it (that is why its copy constructor is deleted). A material owns NOTHING:
// it is a handful of floats. Copying is therefore harmless, which is what lets
// a loader return it by value.

namespace Prime {

    class MaterialResource {
        public:
            // ---- COLOUR ----
            //
            // The base colour of the surface, linear RGB in 0..1.
            //
            // WHY Vec3 AND NOT Vec4: alpha is a property of DRAW ORDER
            // (transparency blending), not of the material, and Vec4 is not a
            // bindable FieldType. Keeping it Vec3 means every field here can be
            // driven from a DataSource like everything else on a node.
            Vec3 albedo = Vec3(0.85f, 0.85f, 0.90f);

            // ---- SURFACE RESPONSE ----
            //
            // 0 = mirror-smooth, 1 = fully rough. The renderer does not use this
            // yet - the shading model is Lambert only - but the data exists so a
            // material file written today is not invalidated when specular lands.
            float roughness = 0.5f;

            // 0 = dielectric (plastic, wood), 1 = metal. Metals tint their
            // reflections with the albedo; dielectrics do not.
            float metallic = 0.0f;

            // ---- THE G-BUFFER EXTRAS ----

            // Index of refraction. Air 1.0, water 1.33, glass 1.5, diamond 2.42.
            // Used for the Fresnel response and for refraction.
            //
            // WHY IT IS NOT DERIVED FROM metallic: the two are independent. A
            // metal has no meaningful real IOR (its response is a complex index),
            // while a dielectric's IOR is the single number that defines it.
            float ior = 1.5f;

            // ---- ACOUSTIC PROPERTIES (for raytraced audio) ----
            //
            // Sound is reflected, absorbed and transmitted by surfaces exactly as
            // light is, so the same material describes both. That is why these
            // live here rather than in a separate audio material.
            //
            // absorption: how much sound energy the surface takes in.
            //   0 = a hard wall reflecting everything; 1 = an open window.
            //   Concrete ~0.02, carpet ~0.6.
            // transmission: how much passes THROUGH. A glass wall transmits
            //   both sound and light.
            float absorption = 0.02f;
            float transmission = 0.0f;

            // ---- EMISSION ----
            //
            // A surface that gives off its own light. NOT a Light3D: a light is a
            // thing in the world with a SHAPE, an emissive surface is a property
            // of geometry. The two will eventually meet (an emissive mesh can
            // become a PolyLight3D source), but for now emission is a colour
            // added to the shading result.
            Vec3 emission = Vec3(0.0f, 0.0f, 0.0f);

            // ---- IDENTITY ----
            //
            // Which file this came from. Same role as MeshResource::path(): the
            // cache is keyed by it, and it is what a diagnostic prints.
            FileSystem::Path sourcePath;
    };

}
