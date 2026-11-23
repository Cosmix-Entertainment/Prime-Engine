
#include "Engine.hpp"

#include "../OS/Time/time.hpp"

#include <cstdio>
#include <cstdarg>

#include "../../Platform/SDL/platform.h"

#include "../../Rendering/GPU/GPU.hpp"

// The startup check compares the class database with the reflection table, so
// both headers are needed here.
#include "../Registry/Registry.hpp"
#include "../Registry/Reflection.hpp"

Engine::Engine() {

}

Engine::~Engine() {

}

namespace Prime {

    void log(const char* where, const char* who, const char* msg, ...) {
        // STEP 1: print the prefix with LITERAL format strings.
        //
        // The prefix is assembled from runtime strings (where, who), so it is
        // printed field by field with %s - never passed as a format itself.
        // Passing a runtime-built string as printf's format is the classic
        // "%" injection bug: a stray % in the text makes printf read garbage
        // off the stack. Doing it this way keeps every format string a literal.
        std::printf("[%s] ", Time::LongNow().c_str());
        std::printf("[%s] ", where);

        if (who != nullptr && who[0] != '\0') {
            std::printf("[%s] ", who);
        }

        // STEP 2: print the message with the CALLER's format string.
        //
        // msg is the format here, not a piece of a larger one. That is what
        // lets [[gnu::format(printf, 3, 4)]] type-check the call - the
        // compiler sees msg and the arguments that follow it.
        //
        // The brackets around the message are literal text around vprintf, not
        // part of the format, so a message containing '%' still cannot escape.
        std::printf("[");
        std::va_list args;
        va_start(args, msg);
        std::vprintf(msg, args);
        va_end(args);
        std::printf("]");

        std::printf("\n");

        // FLUSH AFTER EVERY LINE.
        //
        // Why: stdout is LINE-buffered on a terminal, so it normally flushes at
        // the newline anyway. But when redirected to a FILE - which is exactly
        // what a detached run does - C switches to FULL buffering (often 4-8 KB),
        // so the last few hundred lines sit in memory. Kill the process and they
        // are gone: the log ends mid-line, which looks like a crash at a random
        // point and sends you chasing a bug that does not exist.
        //
        // The cost is one write syscall per log line. Logging is already I/O;
        // losing logs to diagnose a performance problem would be a bad trade.
        std::fflush(stdout);
    }

}

// ---------------------------------------------------------------------------
// Startup check: do the class database and the reflection table agree?
// ---------------------------------------------------------------------------
//
// WHY THIS EXISTS
// ---------------
// A class registers itself from Autoject's static initialiser, which only runs
// if the class is actually CONSTRUCTED somewhere. A class whose constructor is
// declared but never defined compiles fine, links fine (nothing constructs it),
// and then silently never appears in the database - so RequestCreate("Thing")
// fails at runtime with no clue why.
//
// That is not hypothetical: AudioSource3D sat in the tree exactly like that,
// compiled into the binary, absent from the database, and nothing said so.
//
// The check is cheap (a handful of string compares, once, at startup) and turns
// a silent runtime failure into a named warning at the moment the engine comes
// up.
static void checkRegistriesAgree() {
    // Both tables should hold exactly the same classes: Autoject registers the
    // factory, registerType<T>() registers the fields, and both run from the
    // same static initialiser. If one is missing, something did not run.
    for (const auto& entry : exposedDB::GetData()) {
        if (findType(entry.first.c_str()) == nullptr) {
            Prime::log("Engine", "StartupCheck",
                "Class '%s' has a factory but no reflected fields - "
                "registerType did not run for it", entry.first.c_str());
        }
    }

    for (const TypeInfo& info : typeRegistry()) {
        if (exposedDB::GetData().count(info.name) == 0) {
            Prime::log("Engine", "StartupCheck",
                "Type '%s' has reflected fields but no factory - "
                "Autoject did not register it", info.name);
        }
    }

    Prime::log("Engine", "StartupCheck",
        "%zu classes, %zu reflected types",
        exposedDB::GetData().size(), typeRegistry().size());
}

int Engine::EngineInit() {
    if (!init_platform()) {
        Prime::log("Engine", "Init", "Platform Init Failed");
        return 1;
    }

    // Run AFTER the platform is up: registration happens during static
    // initialisation, which is already complete by the time main() runs, so
    // both tables are populated and can be compared.
    checkRegistriesAgree();

    return 0;
}

void Engine::EngineShutdown() {
    // Symmetric with EngineInit. Deliberately does NOT touch the object tree -
    // that is RegistryShutdown()'s job, and it must run first: a TLWindow's
    // destructor calls destroy_window(), which needs a live GPU device.
    //
    // ---- RELEASE THE GPU DEVICE BEFORE THE WINDOW SYSTEM ----
    //
    // In the Dawn path the GPU device is NOT owned by SDL: Dawn made its own
    // Vulkan instance and its own threads. Nothing released it, so cleanup_sdl()
    // ran SDL_Quit() - closing the X11 display - while Dawn still held a surface
    // built from that display and its worker threads were still alive. The
    // process then aborted at exit with "buffer overflow detected", which reads
    // like memory corruption but is really teardown in the wrong order.
    //
    // The rule: a GPU device must be released BEFORE the window system it draws
    // into. RegistryShutdown() has already destroyed the tree (and therefore the
    // swapchain and every texture) by the time this runs, so this is the last GPU
    // object left.
    //
    // This is unconditional now that Dawn is the only backend. It used to be
    // guarded on the backend; leaving it unguarded is the point of Step 4 - there
    // is nothing to branch on.
    Prime::GPU::Device* dev = Prime::GPU::createDevice();
    if (dev != nullptr) {
        Prime::GPU::destroyDevice(dev);
    }

    cleanup_platform();
}
