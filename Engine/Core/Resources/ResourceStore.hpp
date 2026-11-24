#pragma once

#include "../OS/FileSystem/filesystem.hpp"

#include "../Log/Engine.hpp"

#include <memory>
#include <string>
#include <unordered_map>

// ===========================================================================
// Engine/Core/Resources/ResourceStore.hpp - one typed cache, reusable for ANY
// resource type
// ===========================================================================
//
// THE PROBLEM THIS SOLVES
// -----------------------
// ResourceCache used to be written for meshes specifically: a member of type
//
//     std::unordered_map<std::string, std::shared_ptr<MeshResource>>
//
// and a method called getMesh(). Adding a material, a font or a curve meant
// editing the cache itself - which is backwards. A cache is a POLICY (load
// once, share by path, release when unused); what it stores is a detail that
// should not require touching it.
//
// This is that policy, extracted, parameterised on the resource type. Adding a
// resource type is now one line in ResourceCache rather than a rewrite.
//
// WHY A TEMPLATE AND NOT A TYPE-ERASED BASE CLASS
// -----------------------------------------------
// Type erasure would need a common base with virtual functions, and every
// resource would have to inherit it. But a resource is PLAIN DATA - a material
// is six floats and a path. Forcing it to inherit a polymorphic base adds a
// vtable and a base-class dependency to something that should be trivially
// copyable in spirit. A template costs nothing and keeps resources as data.
//
// WHY THE LOADER IS A PARAMETER AND NOT A TEMPLATE ARGUMENT
// --------------------------------------------------------
// Some resources need a GPU device to load (a mesh uploads buffers); others do
// not (a material is just numbers). A loader that took a fixed signature could
// not serve both. Taking the loader at the CALL SITE lets each caller capture
// whatever it needs:
//
//     meshes.get(path, [device](const Path& p) { return loadMesh(device, p); });
//     materials.get(path, [](const Path& p) { return loadMaterial(p); });
//
// The store stays ignorant of GPUs, windows and nodes - which is exactly what
// lets it be tested with no device at all.

namespace Prime {

    template <typename T>
    class ResourceStore {
        public:
            // Get the resource for a path, loading it on first request.
            //
            // Every later request for the SAME path returns the SAME object.
            // That is the whole point of a cache: two meshes asking for one file
            // must share one parse and one GPU buffer, not two of each.
            //
            // Returns nullptr when the loader cannot produce a resource. A
            // nullptr is a normal answer - a missing asset is not a crash, and a
            // caller that dereferences it without checking is the bug.
            //
            // WHY THE PATH IS NORMALISED FIRST: "assets/./crate.obj" and
            // "assets/crate.obj" name the same file, so they must hit the same
            // entry. Without normalising, the same file is loaded twice - which
            // is the exact waste this cache exists to prevent.
            template <typename Loader>
            std::shared_ptr<T> get(const FileSystem::Path& path, Loader&& loader) {
                FileSystem::Path normalised = FileSystem::normalise(path);
                std::string key = normalised.str();

                // Already loaded? Return the same object, do no work.
                auto it = entries.find(key);
                if (it != entries.end()) {
                    return it->second;
                }

                std::shared_ptr<T> resource = loader(normalised);
                if (!resource) {
                    // NOT CACHED ON FAILURE, deliberately: a file that failed to
                    // load may be fixed and reloaded (an artist saves it again),
                    // so a permanent negative entry would hide the fix until
                    // restart.
                    Prime::log("ResourceStore", key.c_str(),
                               "Load Failed Or Empty - Not Cached");
                    return nullptr;
                }

                entries.emplace(key, resource);
                return resource;
            }

            // How many resources this store holds. For diagnostics.
            size_t size() const { return entries.size(); }

            // Drop every entry. The cache's own reference goes; a resource lives
            // on if anything else still holds a shared_ptr.
            //
            // WHY THIS MATTERS AT SHUTDOWN: a mesh resource releases its GPU
            // buffers in its destructor, and that must happen while the device
            // is still alive. Dropping the store FIRST, then the device, is the
            // order that avoids a use-after-free.
            void clear() { entries.clear(); }

        private:
            // Keyed by the normalised path string. shared_ptr, so the store
            // holds one reference and a resource stays alive while EITHER the
            // store OR a user holds it.
            std::unordered_map<std::string, std::shared_ptr<T>> entries;
    };

}
