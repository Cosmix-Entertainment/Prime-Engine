
#pragma once

#include "../../../Core/Registry/Registry.hpp"
#include "../../../Core/Exposed/Exposed.hpp"
#include "../../../Core/Handle/Handle.hpp"
#include "../../../Core/VM/VM.hpp"
#include "../../../Core/languages/ORB/builder.hpp"

#include <memory>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Script - behaviour for a node, in ORB.
// ---------------------------------------------------------------------------
// A component, not a node: it attaches to an owner and acts on that owner.
// That is what makes a Camera work without Camera knowing any behaviour - the
// Camera owns a Transform and a Viewpoint, and a Script drives one from the
// other.
//
// WHY THE SYSCALLS ARE GENERIC:
// one syscall with an int op and a NAME in the data section, not one syscall per
// property. Adding a new property to any class needs no new syscall and no new
// lambda - the name is looked up through Reflection at run time. A syscall that
// hardcoded SetPosition would need a SetRotation, SetScale, SetColour... forever.
//
// HOW A SCRIPT FINDS WHAT TO TOUCH:
// it starts at its OWNER and walks the tree with the relative-object ops: get my
// owner, list its children, find the one whose class is Transform3D, then set
// "rotation" on it. Handles throughout, so a deleted object resolves to nullptr
// and the op is a no-op instead of a crash.
PrimeExposed(Script, Prime::Kinetic::Exposed) {

    public:
        // The compiled program and the running VM. Both live here, so two
        // scripts running the same bytecode keep separate state.
        std::shared_ptr<Prime::ORB::Program> program;
        std::unique_ptr<Prime::ORB::VM> vm;

        // Last VM error, kept so a bad script says why rather than silently
        // doing nothing.
        std::string lastError;

        Script();
        virtual ~Script();

        // Compiles nothing: takes bytes already built. Returns false with
        // lastError set if the bytes do not load.
        bool Load(const std::vector<uint8_t>& bytes);

        // Runs the script once. Safe to call every frame; a failed run sets
        // lastError and does not throw.
        void RunOnce();

        virtual void Process();

        // op codes for the one generic syscall. PUBLIC because whoever builds a
        // program (a script file, or a probe) has to name the op it wants.
        enum Op : uint64_t {
            GetProperty = 0,   // name, handle          -> value in reg 4..6
            SetProperty = 1,   // name, handle, value   -> value in reg 4..6
            GetParent   = 2,   // handle                -> handle in reg 4
            GetChildCount = 3, // handle                -> count in reg 4
            GetChild    = 4,   // handle, index         -> handle in reg 4
            GetClass    = 5,   // handle                -> name address in reg 4
            Log         = 6,   // value                 -> prints it
            // The script's own handle, so a walk can start from itself: GetSelf,
            // then GetParent to reach the owner, then its children.
            GetSelf     = 7,   // (none)                -> handle in reg 4
            // Compare a handle's class to a name. 1 in reg 4 on match, 0 on not.
            IsClass     = 8    // handle, name          -> 1/0 in reg 4
        };

    private:
        // The one generic syscall. Everything the engine offers goes through it.
        void BindSyscalls();
};

