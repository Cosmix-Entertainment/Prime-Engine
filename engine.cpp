
#include "third_party_libraries/wasmtime/crates/c-api/include/wasmtime.hh"
#include <iostream>
#include <fstream>
#include <vector>
#include <string>


// Helper to read WASM file
std::vector<uint8_t> read_wasm_file(const char* path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        std::cerr << "Failed to open: " << path << std::endl;
        exit(1);
    }

    size_t size = file.tellg();
    file.seekg(0);

    std::vector<uint8_t> buffer(size);
    file.read(reinterpret_cast<char*>(buffer.data()), size);
    return buffer;
}

int main() {

    wasmtime::Engine engine;
    wasmtime::Store store(engine);


    std::cout << "=== Prime Engine - WASM Module Test ===\n";

    // Load the physics module
    auto wasm_bytes = read_wasm_file("testing.pe.wasm");

    auto module_result = wasmtime::Module::compile(engine, wasm_bytes);

    if (!module_result) {
        std::cerr << "Failed to compile WASM module!\n";
        return 1;
    }
    auto module = module_result.unwrap();




    auto log_function_type = wasmtime::FuncType({wasmtime::ValKind::I32, wasmtime::ValKind::I32}, {});

    auto log_func = wasmtime::Func::wrap(store, [](wasmtime::Caller caller, int32_t msg_ptr, int32_t msg_len) -> std::monostate{
            auto memory_export = caller.get_export("memory");
            if (!memory_export) {
                std::cout << "[WASM LOG]: (no memory)\n";
                return std::monostate{};
            }

            auto memory = std::get_if<wasmtime::Memory>(&(*memory_export));
            if (!memory) {
                std::cout << "[WASM LOG]: (invalid memory)\n";
                return std::monostate{};
            }

            auto data = memory->data(caller);
            std::string msg(reinterpret_cast<const char*>(data.data() + msg_ptr), msg_len);
            std::cout << "[WASM LOG]: " << msg << std::endl;

            return std::monostate{};

        });

    std::vector<wasmtime::Extern> imports = { log_func };

    auto Instance = wasmtime::Instance::create(store, module, imports).unwrap();
    auto init_func = std::get<wasmtime::Func>(*Instance.get(store, "init"));

    // This creates the typed wrapper
    auto typed_func = init_func.typed<std::tuple<>, std::monostate>(store).unwrap();

    // This actually calls the function
    auto call_result = typed_func.call(store, std::tuple<>());
    if (!call_result) {
        std::cerr << "Function call failed!" << std::endl;
        return 1;
    }

    return 0;

}
