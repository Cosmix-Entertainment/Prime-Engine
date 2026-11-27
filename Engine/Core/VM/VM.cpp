
#include "VM.hpp"

namespace Prime::ORB {

namespace {

Value fromBits(T t, uint64_t bits) {
    Value v; v.t = t;
    int w = widthOf(t) * 8;
    if (w < 64) {
        uint64_t m = (1ull << w) - 1;
        bits &= m;
        if (isSigned(t) && ((bits >> (w - 1)) & 1)) bits |= ~m;
    }
    v.u = bits;
    return v;
}

Value fromDouble(T t, double d) {
    Value v; v.t = t;
    v.f = (t == T::F32) ? (double)(float)d : d;
    return v;
}

double asDouble(const Value& v) {
    if (isFloat(v.t)) return v.f;
    return isSigned(v.t) ? (double)v.i : (double)v.u;
}

Value convert(T t, const Value& v) {
    if (isFloat(t))   return fromDouble(t, asDouble(v));
    if (isFloat(v.t)) return fromBits(t, (uint64_t)(int64_t)v.f);
    return fromBits(t, v.u);
}

Value decodeRaw(T t, uint64_t raw) {
    if (t == T::F16) return fromDouble(t, halfToFloat((uint16_t)raw));
    if (t == T::F32) { float f; uint32_t b = (uint32_t)raw; std::memcpy(&f, &b, 4); return fromDouble(t, f); }
    if (t == T::F64) { double d; std::memcpy(&d, &raw, 8); return fromDouble(t, d); }
    return fromBits(t, raw);
}

int compare(const Value& a, const Value& b) {
    if (isFloat(a.t) || isFloat(b.t)) { double x = asDouble(a), y = asDouble(b); return x < y ? -1 : x > y; }
    if (!isSigned(a.t) && !isSigned(b.t)) return a.u < b.u ? -1 : a.u > b.u;
    return a.i < b.i ? -1 : a.i > b.i;
}

} // namespace

// ---- Program -------------------------------------------------------------

bool Program::load(const std::vector<uint8_t>& f, std::string& err) {
    if (f.size() < HEADER_SIZE || std::memcmp(f.data(), "ORB", 3) != 0) { err = "not an ORB file"; return false; }
    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &f[o], 4); return v; };
    mainOffset = u32(3);
    uint32_t relocCount = u32(7), dataOff = u32(11);
    size_t codeStart = HEADER_SIZE + (size_t)relocCount * 8;
    if (codeStart > dataOff || dataOff > f.size()) { err = "corrupt header"; return false; }

    code.assign(f.begin() + codeStart, f.begin() + dataOff);
    data.assign(f.begin() + dataOff, f.end());

    for (uint32_t i = 0; i < relocCount; ++i) {
        uint64_t r; std::memcpy(&r, &f[HEADER_SIZE + (size_t)i * 8], 8);
        if (r + 8 > code.size()) { err = "relocation out of range"; return false; }
        uint64_t v; std::memcpy(&v, &code[r], 8);
        v += DATA_BASE;                                   // data offset -> VM address
        std::memcpy(&code[r], &v, 8);
    }
    if (mainOffset >= code.size()) { err = "bad main offset"; return false; }
    return true;
}

// ---- VM: setup & memory --------------------------------------------------

VM::VM(const Program& p, size_t memSize) : prog_(p), mem_(memSize) {
    if (mem_.size() < DATA_BASE + p.data.size()) mem_.resize(DATA_BASE + p.data.size());
    if (!p.data.empty()) std::memcpy(&mem_[DATA_BASE], p.data.data(), p.data.size());
}

void VM::bindSyscall(uint64_t id, Syscall fn) { syscalls_[id] = std::move(fn); }
bool VM::runMain(uint64_t budget) { return run(prog_.mainOffset, budget); }

bool VM::fail(const std::string& m) { err_ = m + " (pc=" + std::to_string(pc_) + ")"; return false; }
bool VM::needReg(const Operand& o) { return o.isReg ? true : fail("destination must be a register"); }
bool VM::inBounds(uint64_t a, size_t n) const { return a + n >= a && a + n <= mem_.size(); }
bool VM::checkAddr(uint64_t a, size_t n) {
    if (a < DATA_BASE) return fail("null/guard-page access");
    return inBounds(a, n) ? true : fail("memory access out of bounds");
}

bool VM::readMem(uint64_t a, void* dst, size_t n) {
    if (!inBounds(a, n)) return fail("bad memory read");
    std::memcpy(dst, &mem_[a], n);
    return true;
}
bool VM::writeMem(uint64_t a, const void* src, size_t n) {
    if (!inBounds(a, n)) return fail("bad memory write");
    std::memcpy(&mem_[a], src, n);
    return true;
}
std::string VM::readCString(uint64_t a) {
    std::string s;
    while (a < mem_.size() && mem_[a]) s.push_back((char)mem_[a++]);
    return s;
}

// ---- VM: decoding --------------------------------------------------------

bool VM::fetchRaw(void* dst, size_t n) {
    if (pc_ + n > prog_.code.size()) return fail("truncated instruction");
    std::memcpy(dst, &prog_.code[pc_], n);
    pc_ += n;
    return true;
}

bool VM::readOperand(Operand& o) {
    uint8_t tag;
    if (!fetch(tag)) return false;
    if (tag == TAG_REG) {
        uint64_t r;
        if (!fetch(r)) return false;
        if (r >= NUM_REGS) return fail("bad register index");
        o.isReg = true; o.reg = (size_t)r; o.val = regs_[r];
        return true;
    }
    if (tag > (uint8_t)T::F64) return fail("bad operand tag");
    T t = (T)tag;
    int w = widthOf(t);
    uint64_t raw = 0;
    if (!fetchRaw(&raw, (size_t)w)) return false;        // little-endian host assumed
    o.isReg = false; o.val = decodeRaw(t, raw);
    return true;
}

bool VM::arith(uint8_t op, const Value& a, const Value& b, Value& out) {
    T t = a.t;
    if (isFloat(t) || isFloat(b.t)) {
        double x = asDouble(a), y = asDouble(b), r;
        switch (op) {
            case ADD: r = x + y; break;
            case SUB: r = x - y; break;
            case MUL: r = x * y; break;
            case DIV: r = x / y; break;
            case MOD: r = std::fmod(x, y); break;
            default: return fail("bitwise op on float");
        }
        out = convert(t, fromDouble(T::F64, r));
        return true;
    }
    int w = widthOf(t) * 8;
    bool sg = isSigned(t);
    uint64_t ua = a.u, ub = b.u, r = 0;
    int64_t sa = a.i, sb = b.i;
    switch (op) {
        case ADD: r = ua + ub; break;
        case SUB: r = ua - ub; break;
        case MUL: r = ua * ub; break;
        case DIV:
            if (ub == 0) return fail("division by zero");
            r = sg ? (sb == -1 ? 0 - ua : (uint64_t)(sa / sb)) : ua / ub; break;
        case MOD:
            if (ub == 0) return fail("modulo by zero");
            r = sg ? (sb == -1 ? 0 : (uint64_t)(sa % sb)) : ua % ub; break;
        case AND: r = ua & ub; break;
        case OR:  r = ua | ub; break;
        case XOR: r = ua ^ ub; break;
        case SHL: r = ua << (ub & 63); break;
        case SHR: r = (w < 64 ? (ua & ((1ull << w) - 1)) : ua) >> (ub & 63); break;
        case SAR: {
            int64_t s = (w < 64) ? ((int64_t)(ua << (64 - w))) >> (64 - w) : (int64_t)ua;
            r = (uint64_t)(s >> (ub & 63));
            break;
        }
        default: return fail("bad arithmetic opcode");
    }
    out = fromBits(t, r);
    return true;
}

// ---- VM: the interpreter loop --------------------------------------------

bool VM::run(uint64_t entry, uint64_t budget) {
    err_.clear(); callStack_.clear(); vstack_.clear();
    pc_ = entry; cmp_ = 0;
    const auto& code = prog_.code;

    while (true) {
        if (budget == 0) return fail("instruction budget exceeded");
        --budget;
        if (pc_ >= code.size()) return fail("pc out of range");
        uint8_t op = code[pc_++];

        switch (op) {
            case BLOCK_OPEN: case BLOCK_CLOSE: break;            // structural markers only

            case MOVE: {
                Operand d, s;
                if (!readOperand(d) || !readOperand(s) || !needReg(d)) return false;
                regs_[d.reg] = s.val;
                break;
            }
            case ADD: case SUB: case MUL: case DIV: case MOD: case AND: case OR:
            case XOR: case SHL: case SHR: case SAR: {
                Operand d, s; Value r;
                if (!readOperand(d) || !readOperand(s) || !needReg(d)) return false;
                if (!arith(op, d.val, s.val, r)) return false;
                regs_[d.reg] = r;
                break;
            }
            case NOT: case NEG: {
                Operand d;
                if (!readOperand(d) || !needReg(d)) return false;
                Value& v = regs_[d.reg];
                if (isFloat(v.t)) {
                    if (op == NEG) v.f = -v.f; else return fail("not on float");
                } else {
                    v = fromBits(v.t, op == NOT ? ~v.u : (0 - v.u));
                }
                break;
            }
            case CMP: {
                Operand a, b;
                if (!readOperand(a) || !readOperand(b)) return false;
                cmp_ = compare(a.val, b.val);
                break;
            }
            case JMP: case JMP_EQ: case JMP_NE: case JMP_GT: case JMP_LT: {
                uint64_t tgt;
                if (!fetch(tgt)) return false;
                bool take = op == JMP || (op == JMP_EQ && cmp_ == 0) || (op == JMP_NE && cmp_ != 0) ||
                            (op == JMP_GT && cmp_ > 0) || (op == JMP_LT && cmp_ < 0);
                if (take) {
                    if (tgt >= code.size()) return fail("jump out of range");
                    pc_ = tgt;
                }
                break;
            }
            case CALL: {
                uint64_t tgt;
                if (!fetch(tgt)) return false;
                if (tgt >= code.size()) return fail("call out of range");
                if (callStack_.size() >= MAX_CALL_DEPTH) return fail("call stack overflow");
                callStack_.push_back(pc_);
                pc_ = tgt;
                break;
            }
            case RET:
                if (callStack_.empty()) return true;             // entry function returned: done
                pc_ = callStack_.back(); callStack_.pop_back();
                break;

            case PUSH: {
                Operand s;
                if (!readOperand(s)) return false;
                if (vstack_.size() >= MAX_VSTACK) return fail("value stack overflow");
                vstack_.push_back(s.val);
                break;
            }
            case POP: {
                Operand d;
                if (!readOperand(d) || !needReg(d)) return false;
                if (vstack_.empty()) return fail("value stack underflow");
                regs_[d.reg] = vstack_.back(); vstack_.pop_back();
                break;
            }
            case LOAD: {
                Operand d, a;
                if (!readOperand(d) || !readOperand(a) || !needReg(d)) return false;
                T t = d.val.t; int w = widthOf(t);
                if (!checkAddr(a.val.u, (size_t)w)) return false;
                uint64_t raw = 0;
                std::memcpy(&raw, &mem_[a.val.u], (size_t)w);
                regs_[d.reg] = decodeRaw(t, raw);
                break;
            }
            case STORE: {
                Operand a, v;
                if (!readOperand(a) || !readOperand(v)) return false;
                T t = v.val.t; int w = widthOf(t);
                if (!checkAddr(a.val.u, (size_t)w)) return false;
                uint64_t raw = 0;
                if (t == T::F16)      raw = floatToHalf((float)v.val.f);
                else if (t == T::F32) { float f = (float)v.val.f; uint32_t b; std::memcpy(&b, &f, 4); raw = b; }
                else if (t == T::F64) std::memcpy(&raw, &v.val.f, 8);
                else                  raw = v.val.u;
                std::memcpy(&mem_[a.val.u], &raw, (size_t)w);
                break;
            }
            case SYSCALL: {
                Operand id;
                if (!readOperand(id)) return false;
                auto it = syscalls_.find(id.val.u);
                if (it == syscalls_.end()) return fail("unknown syscall " + std::to_string(id.val.u));
                if (!it->second(*this)) { if (err_.empty()) err_ = "syscall aborted"; return false; }
                break;
            }
            default:
                return fail("illegal opcode " + std::to_string(op));
        }
    }
}

} // namespace orb