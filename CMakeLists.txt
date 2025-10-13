
cmake_minimum_required(VERSION 3.31.6)

project(Prime)

add_executable(Prime Main.cpp)

file(READ "settings.json" SETTINGS_JSON)

string(JSON version GET "${SETTINGS_JSON}" "version")
string(JSON type GET "${SETTINGS_JSON}" "v_type")
string(JSON name GET "${SETTINGS_JSON}" "name")


add_subdirectory(core)


target_link_libraries(Prime ECORE)

set_target_properties(Prime PROPERTIES OUTPUT_NAME "${name}_v${version}_${type}_.x86_64")
