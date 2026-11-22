
#pragma once

namespace Prime {

    // The engine's single log entry point.
    //
    // Format: [time] [where] [who] [message]
    //   where - the subsystem ("Exposed", "Shader", "Main"...)
    //   who   - the specific object, or nullptr/"" when there isn't one
    //   msg   - a printf format string, plus its arguments
    //
    // The [[gnu::format(printf, 3, 4)]] attribute tells GCC that argument 3 is
    // a printf format and argument 4 begins the varargs, so the COMPILER
    // type-checks every call: passing a %d where you meant a %s is a build
    // error, not a crash at runtime. That checking is the entire reason msg is
    // a format string rather than a pre-formatted std::string.
    [[gnu::format(printf, 3, 4)]]
    void log(const char* where, const char* who, const char* msg, ...);

}

// The engine object. A singleton, because there is exactly one engine per
// process and every subsystem needs to reach it.
//
// Why a function-local static rather than a global: it is constructed on first
// use, so there is no static-initialisation-order problem. Same reasoning as
// exposedDB::GetData().
struct Engine {

    static Engine& gInstance() {
        static Engine instance;
        return instance;
    }

    // A singleton must not be copied or moved - two Engines would mean two
    // GPU devices. All four operations are deleted.
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;

    // Bring up the platform (SDL + GPU device). Returns 0 on success.
    int EngineInit();

    // Tear the platform down. Must be called AFTER the object tree is
    // destroyed: a window's destructor needs a live GPU device.
    void EngineShutdown();

    private:
        Engine();
        ~Engine();

};
