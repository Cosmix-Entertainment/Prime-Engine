#pragma once

#include "../Exposed/Exposed.hpp" // Adjust relative path to Exposed.hpp if needed
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Prime::Kinetic {

    class HandleTable {
    public:
        Handle add(Exposed* obj);
        Exposed* resolve(Handle h) const;
        void release(Handle h);
        void clear();

    private:
        struct Slot {
            Exposed* ptr = nullptr;
            uint32_t generation = 0;
        };

        std::vector<Slot> slots;
        std::vector<uint32_t> freeSlots;
    };

    struct C {

        static C& gI() {
            static C instance;
            return instance;
        }

        C(const C&) = delete;
        C& operator=(const C&) = delete;
        C(C&&) = delete;
        C& operator=(C&&) = delete;

        bool Running = true;

        // --- Live Scene State ---
        std::vector<std::unique_ptr<Exposed>>& GetTree() { return tree; }
        HandleTable& GetHandles() { return handles; }

        // --- Object Spawning & Lifecycle ---
        // parent is optional: an invalid handle means top level. Passing one
        // links both ways (child records parent, parent records child) so a
        // script can walk either direction.
        Handle Create(std::string_view className, std::string name = "",
                      Handle parent = Handle{});

        bool Initialize();
        void Run();
        void Deinitialize();

    private:
        C() = default;
        ~C() = default;

        std::vector<std::unique_ptr<Exposed>> tree;
        HandleTable handles;
    };

}
