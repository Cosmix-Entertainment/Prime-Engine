
#include "Proto.h"

std::string GetTime() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    
    std::stringstream ss;
    ss << std::put_time(std::localtime(&time), "%I:%M:%S");
    ss << '.' << std::setfill('0') << std::setw(3) << ms.count();
    ss << std::put_time(std::localtime(&time), " %p");
    return ss.str();
}

void Exposed::TriggerCall(std::string msg) {
    printf("[%s] [Exposed] [%s : %s] [%s]\n",GetTime().c_str(), name.c_str(), UUID.c_str(), msg.c_str());
}

Exposed::Exposed() {
    UUID = generateUUIDv4();
    TriggerCall("Generated UUIDv4");
    
}

Exposed::~Exposed() {
    TriggerCall("Deleted");
}

void Exposed::update() {
    // TriggerCall("Updated");
}

void Exposed::SetName(std::string SetName) {
    name = SetName;

    std::string msg = "Set Name To '" + SetName + "'";
    TriggerCall(msg);
}

void RequestCreate( const char* what, const char* where) {
    auto construct = exposedDB::data[what];

    printf("[%s] [ProtoRuntime] [Create Request Received From '%s']\n", GetTime().c_str(), where);
    printf("[%s] [ProtoRuntime] [Created '%s']\n", GetTime().c_str(), what);
    auto obj = construct();
    exposedDB::View.push_back(std::move(obj));

}

void RegistryShutdown() {
    for (auto it = exposedDB::data.begin(); it != exposedDB::data.end();) {
        printf("[%s] [Register] [Unregistering '%s']\n", GetTime().c_str(), it->first.c_str());
        it = exposedDB::data.erase(it);
    }
}

void Update() {
    // std::cout << "<Prime>[Sys: ProtoRuntime](Engine Update Cycle {" << ProtoInfo::cycle <<"} sent update information to runtime instance .log file)" << std::endl;

    if (exposedDB::View.size() == 0) {
        ProtoInfo::ProtoDoingCycle = false;
        printf("[%s] [ProtoRuntime] [Engine Shutdown]\n", GetTime().c_str());
    }

for (auto iterator = exposedDB::View.begin(); iterator != exposedDB::View.end(); ) {
    if ((*iterator)->queue_deletion) {
        iterator = exposedDB::View.erase(iterator); // returns next iterator
    } else {
        (*iterator)->update();
        ++iterator;
    }
}
    ProtoInfo::cycle += 1;
}

std::string generateUUIDv4() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;

    uint64_t random1 = dis(gen);
    uint64_t random2 = dis(gen);

    unsigned char bytes[16];
    for (int i = 0; i < 8; i++) {
        bytes[i] = (random1 >> (i * 8)) & 0xFF;
        bytes[i + 8] = (random2 >> (i * 8)) & 0xFF;
    }

    bytes[6] = (bytes[6] & 0x0F) | 0x40;
    

    bytes[8] = (bytes[8] & 0x3F) | 0x80;
    
    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    
    for (int i = 0; i < 16; i++) {
        ss << std::setw(2) << static_cast<int>(bytes[i]);
        if (i == 3 || i == 5 || i == 7 || i == 9) {
            ss << "-";
        }
    }
    
    return ss.str();
}