
#pragma once

#include "string"

#include "../Handle/Handle.hpp"

#include "../Reflection/Reflection.hpp"
#include <format>
#include <vector>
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

        // ---- tree ---------------------------------------------------------
        // parent: who owns this. children: what this owns. Handles rather than
        // pointers so reallocation of Kinetic's tree cannot dangle them, and so
        // a deleted parent resolves to nullptr instead of garbage.
        //
        // A script walks these: "get my owner, list its children, find the one
        // whose class is Transform3D, set its rotation". That is why they are
        // here rather than only in Kinetic.
        Handle parent;
        std::vector<Handle> children;

        Exposed* Parent() const;
        std::vector<Exposed*> Children() const;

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

        // nullptr when the member is unknown, instead of throwing. A script's
        // lookup is by name from a buffer, so a typo must be a no-op rather than
        // an exception that unwinds through the VM.
        const Prime::Reflection::Field* FindField(std::string_view memberName) const;

        private:
            const Prime::Reflection::Field* FindFieldOrThrow(std::string_view memberName) const;

};
}