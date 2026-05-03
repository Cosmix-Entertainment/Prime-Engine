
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
    static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>>& GetData() {
        static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>> data;
        return data;
    }

    static std::vector<std::unique_ptr<Exposed>>& GetView() {
        static std::vector<std::unique_ptr<Exposed>> view;
        return view;
    }
};

void RequestCreate(const char* what, const char* where);

void RegistryShutdown();

void Update();

#define PRM_RegisterClass(ClassName) \
    bool ClassName##PrimeConstructor = []{\
    exposedDB::GetData()[#ClassName] = []() -> std::unique_ptr<Exposed> { \
        return std::make_unique<ClassName>();}; \
    std::cout << "[" << GetTime() <<"] [Register] [Registering Class '" << #ClassName << "']" << std::endl; \
    return true; \
    }();
