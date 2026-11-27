
#pragma once

namespace Prime::Engine {
    
    struct Monorail {

        static Monorail& gI() {
            static Monorail instance; // Initialized once, thread-safe since C++11
            return instance;
    }

    // 2. Delete copy and move constructors/assignments to prevent duplication
    Monorail(const Monorail&) = delete;
    Monorail& operator=(const Monorail&) = delete;
    Monorail(Monorail&&) = delete;
    Monorail& operator=(Monorail&&) = delete;


    private:
    // 3. Keep constructor and destructor private
    Monorail() = default;
    ~Monorail() = default;

    };

}