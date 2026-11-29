
#pragma once

#include <iostream>
#include <string>
#include <random>
#include <sstream>
#include <iomanip>
#include <functional>
#include <unordered_map>
#include <memory>
#include <list>
#include <vector>
#include <chrono>

#include <meta>

class Exposed;

// A Handle is how the engine refers to an object now, instead of a UUID string.
// It is two halves:
//   index      - which slot in the table
//   generation - which LIFECYCLE of that slot
//
// The generation is what makes a stale handle safe. When a slot is released the
// generation advances, so an old handle still naming that index no longer
// matches and resolve() returns nullptr. Without it, a deleted object's index
// would be handed to the next object and an old handle would silently address
// something that is not what it thinks it is.
struct Handle {
    uint32_t index = 0;
    uint32_t generation = 0;
    bool valid() const { return generation != 0; }
};

class HandleTable {
    struct Slot {
        Exposed* ptr = nullptr;
        uint32_t generation = 0;
    };
    std::vector<Slot> slots;
    std::vector<uint32_t> freeSlots;

    public:
        



        Handle add(Exposed* obj);
        Exposed* resolve(Handle h) const;
        void release(Handle h);
        size_t size() const { return slots.size() - freeSlots.size(); }
};

class Exposed {

    std::string name = "DEFAULT";

    protected:
        void SetName(std::string name);

    public:
    bool queue_deletion = false;
        // This object's own handle. Zero until RequestCreate has put it in the
        // table - so inside a constructor it is not yet valid.
        Handle handle;

        Exposed();
        virtual ~Exposed();
        void TriggerCall(std::string msg);
        virtual void Process();
        virtual void OnReady();
};

std::string GetTime();

struct ProtoInfo {
    inline static int cycle = 0;
    inline static bool ProtoDoingCycle = true;
};

struct exposedDB {
    static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>>& GetData() {
        static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>> data;
        return data;
    }

    static std::vector<std::unique_ptr<Exposed>>& GetView() {
        static std::vector<std::unique_ptr<Exposed>> view;
        return view;
    }

    static HandleTable& GetHandles() {
        static HandleTable table;
        
        return table;
    }
};

// Returns the new object's Handle, or an invalid Handle if 'what' is unknown.
Handle RequestCreate(const char* what, const char* where);

void RegistryShutdown();

// MECHANISM: ask the engine to stop after this cycle. Nothing decides WHEN to
// call it - that is policy, and policy belongs to whoever owns the reason
// (Window::Process calls it when its window closes). The engine loop only reads
// the flag.
void RequestShutdown();

void Update();

#define PRM_RegisterClass(ClassName) \
    bool ClassName##PrimeConstructor = []{\
    exposedDB::GetData()[#ClassName] = []() -> std::unique_ptr<Exposed> { \
        return std::make_unique<ClassName>();}; \
    std::cout << "[" << GetTime() <<"] [Register] [Registering Class '" << #ClassName << "']" << std::endl; \
    return true; \
    }();
