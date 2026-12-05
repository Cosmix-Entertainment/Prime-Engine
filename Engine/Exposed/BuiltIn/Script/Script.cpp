
#include "Script.hpp"

// The handle table lives on Kinetic, and Vec3 is what a property like
// "rotation" is set with. Both are only needed here, not in the header.
#include "../../../Core/Kinetic/Kinetic.hpp"
#include "../../../Core/Math/math.hpp"
#include "../../../Core/OS/IO/O/log/log.hpp"

#include <cstdio>

// ---------------------------------------------------------------------------
// The generic syscall. ONE handler for every engine interaction.
// ---------------------------------------------------------------------------
// Arguments, from VM::Syscall: regs 0..3 carry the op and its operands, results
// come back in regs 4..6. Addresses in a register are the .u member (a relocated
// data-section address); values are the .f member (a double).
//
// WHY ONE HANDLER: the op is an int and the property is a NAME, so a new property
// on any class needs no new syscall. The name is looked up in Reflection at run
// time, which means the syscall set never grows.
Script::Script() {

}

Script::~Script() {

}

bool Script::Load(const std::vector<uint8_t>& bytes) {
    // A fresh Program per script, so two scripts running the same bytes keep
    // separate state. Shared because the VM holds a reference to it and the
    // Program must outlive the VM.
    auto prog = std::make_shared<Prime::ORB::Program>();
    std::string err;
    if (!prog->load(bytes, err)) {
        lastError = err;
        return false;
    }

    program = prog;
    vm = std::make_unique<Prime::ORB::VM>(*program);
    BindSyscalls();
    return true;
}

void Script::BindSyscalls() {
    vm->bindSyscall(0, [this](Prime::ORB::VM& v) {
        // The op is a u64 immediate, so read it as .u.
        const uint64_t op = v.reg(0).u;

        // The object is a handle packed into one register (index in the low 32
        // bits, generation in the high 32) so a stale handle stays stale.
        auto resolve = [&]() -> Prime::Kinetic::Exposed* {
            Prime::Kinetic::Handle h;
            h.index      = (uint32_t)(v.reg(1).u & 0xFFFFFFFFu);
            h.generation = (uint32_t)(v.reg(1).u >> 32);
            if (!h.valid()) return nullptr;
            return Prime::Kinetic::C::gI().GetHandles().resolve(h);
        };

        auto pack = [&](Prime::Kinetic::Exposed* e) {
            if (!e) { v.reg(4).u = 0; return; }
            v.reg(4).u = ((uint64_t)e->handle.generation << 32) | e->handle.index;
        };

        switch (op) {
            case SetProperty: {
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) return true;                       // dead target: no-op
                const std::string field = v.readCString(v.reg(2).u);
                // A Vec3 arrives as three doubles in regs 4..6; anything else is
                // one value. Set through Reflection, so the class needs no
                // knowledge of the property.
                if (const auto* f = e->FindField(field)) {
                    if (f->type == std::type_index(typeid(Prime::Math::Vec3))) {
                        Prime::Math::Vec3 vec{ (float)v.reg(4).f, (float)v.reg(5).f, (float)v.reg(6).f };
                        e->SetProperty(field, vec);
                    } else if (f->type == std::type_index(typeid(double))) {
                        e->SetProperty(field, v.reg(4).f);
                    } else if (f->type == std::type_index(typeid(float))) {
                        e->SetProperty(field, (float)v.reg(4).f);
                    } else if (f->type == std::type_index(typeid(std::string))) {
                        e->SetProperty(field, v.readCString(v.reg(4).u));
                    }
                }
                return true;
            }

            case GetProperty: {
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) return true;
                const std::string field = v.readCString(v.reg(2).u);
                if (const auto* f = e->FindField(field)) {
                    if (f->type == std::type_index(typeid(Prime::Math::Vec3))) {
                        Prime::Math::Vec3 vec = e->GetProperty<Prime::Math::Vec3>(field);
                        v.reg(4).f = vec.x; v.reg(5).f = vec.y; v.reg(6).f = vec.z;
                    } else if (f->type == std::type_index(typeid(float))) {
                        v.reg(4).f = e->GetProperty<float>(field);
                    } else if (f->type == std::type_index(typeid(double))) {
                        v.reg(4).f = e->GetProperty<double>(field);
                    }
                }
                return true;
            }

            case GetParent: {
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) return true;
                pack(e->Parent());
                return true;
            }

            case GetChildCount: {
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) { v.reg(4).u = 0; return true; }
                v.reg(4).u = (uint64_t)e->children.size();
                return true;
            }

            case GetChild: {
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) return true;
                const uint64_t i = v.reg(2).u;
                if (i >= e->children.size()) { v.reg(4).u = 0; return true; }
                pack(Prime::Kinetic::C::gI().GetHandles().resolve(e->children[i]));
                return true;
            }

            case GetClass: {
                // The class name is a string_view into static storage, so a
                // script compares it against a name it holds in its own data.
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) { v.reg(4).u = 0; return true; }
                v.reg(4).u = (uint64_t)(uintptr_t)e->ClassName.data();
                return true;
            }

            case GetSelf: {
                // The script's own handle. A walk starts here: GetSelf, then
                // GetParent for the owner, then the owner's children.
                pack(this);
                return true;
            }

            case IsClass: {
                // Compare a handle's class against a name. 1 on match, 0 on not.
                // This is how a walk picks the child it wants without knowing
                // anything about the child's fields.
                Prime::Kinetic::Exposed* e = resolve();
                if (!e) { v.reg(4).u = 0; return true; }
                const std::string want = v.readCString(v.reg(2).u);
                v.reg(4).u = (e->ClassName == want) ? 1 : 0;
                return true;
            }

            case Log: {
                Prime::OS::IO::O::log("Script", name.c_str(), "%.3f", v.reg(4).f);
                return true;
            }
        }
        return true;
    });
}

void Script::RunOnce() {
    if (!vm) { lastError = "no program loaded"; return; }

    if (!vm->runMain()) {
        lastError = vm->error();
        // Log a failing run, so a bad script says why instead of silently
        // doing nothing.
        Prime::OS::IO::O::log("Script", name.c_str(), "run failed: %s", lastError.c_str());
    }
}

void Script::Process() {
    RunOnce();
}
