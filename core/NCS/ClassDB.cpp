//
// Created by jmcbride on 10/13/25.
//

#include "ClassDB.h"





void ClassDB::registerClass(NCS *ncs, const std::vector<Component*> &components, const std::string &name, const std::string &parent) {
    registers.emplace_back(ClassRegisterData{ncs, components, parent, name});

}
