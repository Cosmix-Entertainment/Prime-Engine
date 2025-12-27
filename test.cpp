#include "Engine/modules/math/math.inc.hpp"

// Mark functions for export so they're visible to your C++ engine
#ifdef __EMSCRIPTEN__
    #define EXPORT __attribute__((visibility("default")))
#else
    #define EXPORT
#endif



extern "C" {

    // These are functions your C++ engine will provide (host functions)
    // We declare them here so our WASM module can call them
    extern void log_message(const char* msg, int len);
    
    // These are functions we're exporting that your engine can call
    EXPORT
    void init() {
        const char* msg = "Physics module initialized!";
        log_message(msg, 27);
    }
    
    EXPORT
    void physics_update(float delta_time) {
        // Simple physics simulation example
        const char* msg = "Physics tick!";
        log_message(msg, 13);
        
        // Your actual physics code would go here
        // Update positions, velocities, collisions, etc.
    }
    
    EXPORT
    float calculate_distance(float x1, float y1, float x2, float y2) {
        float dx = x2 - x1;
        float dy = y2 - y1;
        return pstd::sqrt(dx * dx + dy * dy);
    }
    
    EXPORT
    int get_version() {
        return 1; // Module version
    }
}