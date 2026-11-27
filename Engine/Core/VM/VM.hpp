
#pragma once

#include "../languages/ORB/isa.hpp"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Prime::ORB {

// A runtime value. Integers are stored sign/zero-extended to 64 bits, floats as double.
struct Value {
    T t = T::I64;
    union { int64_t i; uint64_t u; double f; };
    Value() : i(0) {}
};

// A loaded, relocated program. Immutable after load(), so one Program can be shared
// by many VM instances (e.g. one VM per scripted entity).
struct Program {
    std::vector<uint8_t> code, data;
    uint32_t mainOffset = 0;

    bool load(const std::vector<uint8_t>& file, std::string& err);
};

class VM {
public:
    // Engine syscall. Read args from vm.reg(0..5), write the result to vm.reg(0).
    // Return false to abort the script (set nothing; the VM reports "syscall aborted").
    using Syscall = std::function<bool(VM&)>;

    static constexpr size_t NUM_REGS = 256, MAX_CALL_DEPTH = 1024, MAX_VSTACK = 65536;

    // The Program must outlive the VM.
    explicit VM(const Program& program, size_t memSize = 1 << 20);

    void bindSyscall(uint64_t id, Syscall fn);

    // Run until the entry function returns, an error occurs, or the budget runs out.
    bool runMain(uint64_t instructionBudget = 10'000'000);
    bool run(uint64_t entryOffset, uint64_t instructionBudget);

    const std::string& error() const { return err_; }

    // Helpers for syscall implementations
    Value& reg(size_t i) { return regs_[i]; }
    bool readMem(uint64_t addr, void* dst, size_t n);
    bool writeMem(uint64_t addr, const void* src, size_t n);
    std::string readCString(uint64_t addr);

private:
    struct Operand { bool isReg = false; size_t reg = 0; Value val; };

    const Program& prog_;
    std::vector<uint8_t> mem_;
    Value regs_[NUM_REGS];
    std::vector<Value> vstack_;
    std::vector<uint64_t> callStack_;
    std::unordered_map<uint64_t, Syscall> syscalls_;
    uint64_t pc_ = 0;
    int cmp_ = 0;
    std::string err_;

    bool fail(const std::string& msg);
    bool needReg(const Operand& o);
    bool inBounds(uint64_t addr, size_t n) const;
    bool checkAddr(uint64_t addr, size_t n);
    bool fetchRaw(void* dst, size_t n);
    template <class X> bool fetch(X& x) { return fetchRaw(&x, sizeof(X)); }
    bool readOperand(Operand& o);
    bool arith(uint8_t op, const Value& a, const Value& b, Value& out);
};

}