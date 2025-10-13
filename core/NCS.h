//
// Created by jmcbride on 10/11/25.
//

#pragma once

#include <memory>
#include <typeindex>
#include <unordered_map>

#include "variants/Sname.h"

// Base Component class that all components inherit from
class Component {
public:
    virtual ~Component() = default;

    // Optional lifecycle hooks
    virtual void onAttach() {}
    virtual void onDetach() {}
    virtual void update(float deltaTime) {}
};

// Node-Component System class
class NCS {
private:
    // type_index as key for O(1) component lookup
    std::unordered_map<std::type_index, std::unique_ptr<Component>> m_components;

public:
    // Add component to this NCS
    template<typename T, typename... Args>
    T* addComponent(Args&&... args) {
        static_assert(std::is_base_of_v<Component, T>,
                      "T must inherit from Component");

        const auto typeIndex = std::type_index(typeid(T));

        // Create the component
        auto component = std::make_unique<T>(std::forward<Args>(args)...);
        T* ptr = component.get();

        // Store it
        m_components[typeIndex] = std::move(component);

        // Call lifecycle hook
        ptr->onAttach();

        return ptr;
    }

    // Get a component by type
    template<typename T>
    T* getComponent() {
        const auto typeIndex = std::type_index(typeid(T));

        if (auto it = m_components.find(typeIndex); it != m_components.end()) {
            return static_cast<T*>(it->second.get());
        }

        return nullptr;
    }

    // Check if component exists
    template<typename T>
    bool hasComponent() const {
        auto typeIndex = std::type_index(typeid(T));
        return m_components.find(typeIndex) != m_components.end();
    }

    // Remove a component
    template<typename T>
    bool removeComponent() {
        const auto typeIndex = std::type_index(typeid(T));

        if (auto it = m_components.find(typeIndex); it != m_components.end()) {
            it->second->onDetach();
            m_components.erase(it);
            return true;
        }

        return false;
    }

    // Execute update on all components
    void updateAll(const float deltaTime) {
        for (auto& [type, component] : m_components) {
            component->update(deltaTime);
        }
    }

    // Get all components (for iteration)
    const auto& getAllComponents() const {
        return m_components;
    }
};