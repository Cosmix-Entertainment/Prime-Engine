
#pragma once

#include "string"

#include "../Handle/Handle.hpp"

#include "../Reflection/Reflection.hpp"
#include <format>
#include "../OS/IO/O/log/log.hpp"

namespace Prime::Kinetic {



    class Exposed {

    public:
        bool queue_deletion = false;
        std::string name = "DEFAULT";
        // This object's own handle. Zero until RequestCreate has put it in the
        // table - so inside a constructor it is not yet valid.
        Handle handle;

        Exposed();
        virtual ~Exposed();
        void TriggerCall(std::string msg);
        virtual void Process();
        virtual void OnReady();

        std::string_view ClassName;

        template <typename T>
        T& GetProperty(std::string_view propName) {
            const auto* field = FindFieldOrThrow(propName);
            return field->getAs<T>(this);
        }

        template <typename T>
        void SetProperty(std::string_view propName, T&& value) {
            const auto* field = FindFieldOrThrow(propName);
            field->setAs<T>(this, std::forward<T>(value));
        }

        template <typename... Args>
        std::any Call(std::string_view methodName, Args&&... args) {
            const auto* field = FindFieldOrThrow(methodName);
            return field->call(this, std::forward<Args>(args)...);
        }

        private:
            const Prime::Reflection::Field* FindFieldOrThrow(std::string_view memberName) const;

};
}