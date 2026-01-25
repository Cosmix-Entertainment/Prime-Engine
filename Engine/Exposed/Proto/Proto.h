
#pragma once

#include <iostream>
#include <string>
#include <random>
#include <sstream>
#include <iomanip>
#include <functional>
#include <unordered_map>
#include <memory>
#include <list>

class Exposed {

    std::string name = "DEFAULT";

    std::string UUID = "";
    
    protected:
        void SetName(std::string name);
    
    public:
        Exposed();
        ~Exposed();
        void TriggerCall(std::string msg);
        void update();
};

std::string generateUUIDv4();

struct exposedDB {
    inline static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>> data;
    inline static std::list<std::unique_ptr<Exposed>> View;
};

void CreateExposed();

void Update();

#define PRM_RegisterClass(ClassName) \
    inline bool ClassName##PrimeConstructor = []{\
    exposedDB::data[#ClassName] = []() -> std::unique_ptr<Exposed> { \
        return std::make_unique<ClassName>();}; \
    std::cout << "<Prime>[Sys: Register](Registered class '" << #ClassName << "')" << std::endl; \
    return true; \
    }();
