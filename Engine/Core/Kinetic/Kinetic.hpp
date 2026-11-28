
#pragma once

namespace Prime::Kinetic {

    struct C {

        static C& gI() {
            static C instance;
            return instance;
    }


    C(const C&) = delete;
    C& operator=(const C&) = delete;
    C(C&&) = delete;
    C& operator=(C&&) = delete;


    bool Initialize();
    void Deinitialize();

    private:
        C() = default;
        ~C() = default;

    };

}