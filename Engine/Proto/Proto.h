
#pragma once

#include <iostream>
#include <string>
#include <random>
#include <sstream>
#include <iomanip>

std::string generateUUIDv4();




#define PRM_RegisterClass(ClassName) \
    inline auto ClassName##PrimeConstructor = []() -> Exposed* { return new ClassName(); }; \
    inline bool ClassName##_init = []{ std::cout << "<Prime>[Sys: Register](Registered class '" << #ClassName << "')" << std::endl; return true; }();
