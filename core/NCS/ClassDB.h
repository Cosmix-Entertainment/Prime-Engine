#pragma once

#include <string>
#include <vector>

class NCS;
class Component;


struct ClassRegisterData {
    NCS *ncs;
    std::vector<Component*> components;
    std::string parent;
    std::string name;
};



class ClassDB {
    private:
        static std::vector<ClassRegisterData> registers;
    public:
        static void registerClass(NCS *ncs, const std::vector<Component*> &components, const std::string &name, const std::string &parent);
};
