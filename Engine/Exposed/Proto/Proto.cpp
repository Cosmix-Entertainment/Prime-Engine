
#include "Proto.h"

void Exposed::TriggerCall(std::string msg) {
    std::cout << "<Exposed>(" << name << ":" << UUID << ")[" << msg << "]" << std::endl;
}


Exposed::Exposed() {
    UUID = generateUUIDv4();
    TriggerCall("Generated UUIDv4");
    TriggerCall("Created");
    
}

Exposed::~Exposed() {
    TriggerCall("Deleted");
}

void Exposed::update() {
    TriggerCall("Updated");
}

void Exposed::SetName(std::string SetName) {
    name = SetName;

    std::string msg = "Set Name to '" + SetName + "'";
    TriggerCall(msg);
}

void CreateExposed() {
    auto construct = exposedDB::data["TLWindow"];
    auto obj = construct();
    exposedDB::View.push_back(std::move(obj));

}

void Update() {
    for (const auto& ptr : exposedDB::View) {
        ptr->update();
    }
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