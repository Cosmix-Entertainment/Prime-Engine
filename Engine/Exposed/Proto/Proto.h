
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
#include <chrono>

class Exposed {

    std::string name = "DEFAULT";

    std::string UUID = "";
    
    protected:
        void SetName(std::string name);
    
    public:
    bool queue_deletion = false;
        Exposed();
        virtual ~Exposed();
        void TriggerCall(std::string msg);
        virtual void update();
};

std::string GetTime();

std::string generateUUIDv4();

struct ProtoInfo {
    inline static int cycle = 0;
    inline static bool ProtoDoingCycle = true;
};

struct exposedDB {
    inline static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>>& GetData();
    inline static std::vector<std::unique_ptr<Exposed>> View;
};

void RequestCreate(const char* what, const char* where);

void RegistryShutdown();

void Update();

#define PRM_RegisterClass(ClassName) \
    inline bool ClassName##PrimeConstructor = []{\
    exposedDB::data[#ClassName] = []() -> std::unique_ptr<Exposed> { \
        return std::make_unique<ClassName>();}; \
    std::cout << "[" << GetTime() <<"] [Register] [Registering Class '" << #ClassName << "']" << std::endl; \
    return true; \
    }();
