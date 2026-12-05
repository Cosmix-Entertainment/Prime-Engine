
#pragma once

// ---------------------------------------------------------------------------
// languages/ORB/builder.hpp - writes ORB bytecode from C++.
// ---------------------------------------------------------------------------
// WHY THIS EXISTS:
// Program::load takes compiled bytes, and nothing on this machine produces them
// - there is no assembler and no .orb file anywhere. So a script cannot exist
// until something can emit bytes. This is that something.
//
// WHY A BUILDER AND NOT A COMPILER:
// a real ORB source language is a separate job (lexer, parser, codegen). This
// emits instructions directly from C++, which is enough to prove the whole chain
// - bytes -> Program::load -> VM::run -> syscall -> the engine actually moves -
// without designing a language first.
//
// THE DATA SECTION AND RELOCATIONS:
// a syscall like "set property" needs a NAME ("rotation") to hand to Reflection.
// Names live in the data section, and the code holds their ADDRESSES. An address
// is only known once the data is laid out, so the code carries a placeholder and
// a RELOCATION records where that placeholder is. Program::load walks the reloc
// table and adds DATA_BASE to each one, turning a data offset into a real VM
// address. That is why this builder tracks relocations rather than hardcoding
// addresses.
//
// THE ENCODING, from VM::readOperand:
//   register operand: TAG_REG (0xFF), then u64 index
//   immediate:        a T tag byte, then widthOf(T) bytes, little-endian
// SYSCALL takes one operand (the syscall id); the handler reads its arguments
// from reg 0..5 and writes its result to reg 0.
//
// THE FILE LAYOUT, from Program::load:
//   "ORB", main(u32), relocCount(u32), dataOffset(u32), [reloc u64 x count],
//   code, data

#include "isa.hpp"

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace Prime::ORB {

    class Builder {
    public:
        // reg = value (an F64 immediate). The register is an operand index, not
        // a value: 0..255.
        Builder& Move(uint64_t reg, double value) {
            code.push_back((uint8_t)Op::MOVE);
            Reg(reg);
            Float(value);
            return *this;
        }

        // reg = the ADDRESS of a string in the data section. This is what a
        // syscall gets when it needs a property or class name.
        Builder& MoveAddress(uint64_t reg, uint64_t stringId) {
            code.push_back((uint8_t)Op::MOVE);
            Reg(reg);
            Address(stringId);
            return *this;
        }

        // Call syscall `id`. Arguments go in regs 0..5 first (see Move).
        Builder& Syscall(uint64_t id) {
            code.push_back((uint8_t)Op::SYSCALL);
            UInt(id);
            return *this;
        }

        // End of the entry function. A RET with an empty call stack stops the VM.
        Builder& Return() {
            code.push_back((uint8_t)Op::RET);
            return *this;
        }

        // Adds a NUL-terminated string to the data section and returns its
        // offset. That offset is what MoveAddress takes, and it is the value a
        // relocation later turns into a real VM address.
        uint64_t AddString(const std::string& s) {
            uint64_t offset = data.size();
            data.insert(data.end(), s.begin(), s.end());
            data.push_back(0);
            return offset;
        }

        // ---- control flow -------------------------------------------------
        // A jump takes a RAW absolute pc, which is only known once the code is
        // laid out. So a jump to a not-yet-emitted label records a placeholder
        // and the label fixes it up in Place(), at Build time. That is what lets
        // a loop be written forwards.
        Builder& Label(const std::string& name) {
            labels[name] = code.size();
            return *this;
        }

        Builder& Jmp(const std::string& label) {
            code.push_back((uint8_t)Op::JMP);
            pendingJumps.push_back({ label, code.size() });
            Put64(code, 0);                      // patched in Build
            return *this;
        }

        // CMP a, b - sets the comparison register that JmpEq/JmpNe/JmpLt/JmpGt
        // read. Registers are operand indices.
        Builder& Cmp(uint64_t a, uint64_t b) {
            code.push_back((uint8_t)Op::CMP);
            Reg(a);
            Reg(b);
            return *this;
        }

        Builder& JmpEq(const std::string& label) { return Cond(Op::JMP_EQ, label); }
        Builder& JmpNe(const std::string& label) { return Cond(Op::JMP_NE, label); }
        Builder& JmpLt(const std::string& label) { return Cond(Op::JMP_LT, label); }
        Builder& JmpGt(const std::string& label) { return Cond(Op::JMP_GT, label); }

        // Adds 1 to a register (an integer register).
        Builder& AddOne(uint64_t reg) {
            code.push_back((uint8_t)Op::ADD);
            Reg(reg);
            UInt(1);
            return *this;
        }

        // reg = integer immediate (a U64, not a double).
        Builder& MoveInt(uint64_t reg, uint64_t value) {
            code.push_back((uint8_t)Op::MOVE);
            Reg(reg);
            UInt(value);
            return *this;
        }

        // Copies a register (integer or float - MOVE is a plain copy).
        Builder& Copy(uint64_t dst, uint64_t src) {
            code.push_back((uint8_t)Op::MOVE);
            Reg(dst);
            Reg(src);
            return *this;
        }

        // Assembles header, relocations, code and data. Empty vector means the
        // program is malformed (no instructions at all, or a jump to a label
        // that was never placed).
        std::vector<uint8_t> Build() const {
            std::vector<uint8_t> out;
            if (code.empty()) return out;

            // Work on a copy: jumps are patched here, and Build is const.
            std::vector<uint8_t> patched = code;

            // Resolve every pending jump to its label's pc. A jump to an unknown
            // label is left at 0 and the caller can see it never moved - a label
            // that was never placed is a builder bug, not a runtime one.
            for (const PendingJump& j : pendingJumps) {
                auto it = labels.find(j.label);
                if (it == labels.end()) return {};
                uint64_t target = it->second;
                std::memcpy(&patched[j.at], &target, 8);
            }

            out.insert(out.end(), { 'O', 'R', 'B' });
            Put32(out, 0);                                   // main offset
            Put32(out, (uint32_t)relocations.size());        // reloc count
            // data offset = end of the reloc table plus the code
            Put32(out, (uint32_t)(HEADER_SIZE + relocations.size() * 8 + patched.size()));
            for (uint64_t r : relocations) Put64(out, r);    // where the placeholders sit
            out.insert(out.end(), patched.begin(), patched.end());
            out.insert(out.end(), data.begin(), data.end());
            return out;
        }

    private:
        // A jump whose target is not known yet: label to jump to, and where in
        // the code its 8-byte target sits.
        struct PendingJump { std::string label; size_t at; };

        Builder& Cond(Op op, const std::string& label) {
            code.push_back((uint8_t)op);
            pendingJumps.push_back({ label, code.size() });
            Put64(code, 0);                      // patched in Build
            return *this;
        }

        void Reg(uint64_t index) {
            code.push_back(TAG_REG);
            Put64(code, index);
        }
        void UInt(uint64_t v) {
            code.push_back((uint8_t)T::U64);
            Put64(code, v);
        }
        void Float(double v) {
            code.push_back((uint8_t)T::F64);
            uint64_t bits;
            std::memcpy(&bits, &v, sizeof bits);
            Put64(code, bits);
        }
        // Emits a U64 immediate whose value is a data offset, and records the
        // position so Program::load can relocate it to a real address.
        void Address(uint64_t dataOffset) {
            code.push_back((uint8_t)T::U64);
            relocations.push_back(code.size());              // position of the 8 bytes
            Put64(code, dataOffset);
        }
        static void Put32(std::vector<uint8_t>& v, uint32_t x) {
            for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (i * 8)));
        }
        static void Put64(std::vector<uint8_t>& v, uint64_t x) {
            for (int i = 0; i < 8; i++) v.push_back((uint8_t)(x >> (i * 8)));
        }

        std::vector<uint8_t> code;
        std::vector<uint8_t> data;
        std::vector<uint64_t> relocations;
        // label name -> pc, and jumps still waiting for their label
        std::unordered_map<std::string, uint64_t> labels;
        std::vector<PendingJump> pendingJumps;
    };

}
