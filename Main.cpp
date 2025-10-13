// Example components

#include "core/NCS.h"

#include <iostream>

class TransformComponent final : public Component {
public:
    float x = 0.0f, y = 0.0f, z = 0.0f;

    explicit TransformComponent(float x = 0, float y = 0, float z = 0)
        : x(x), y(y), z(z) {}

    void translate(float dx, float dy, float dz) {
        x += dx; y += dy; z += dz;
    }

    void update(float deltaTime) override {
        this->translate(10,0,0);
        std::cout << x << ", " << y << ", " << z << std::endl;
    }
};

class HealthComponent final : public Component {
public:
    int health = 100;
    int maxHealth = 100;

    void takeDamage(const int damage) {
        health = std::max(0, health - damage);
    }

    [[nodiscard]] bool isAlive() const {
        return health > 0;
    }
};

// Using the system
int main() {

    const SName asd("hello");
    const SName dsa("hello");
    const bool d = asd == dsa;
    std::cout << d << std::endl;

}