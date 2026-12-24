// SPDX-License-Identifier: MIT
// Standalone LLVM IR -> Symphony assembly backend. No target-specific regex IR
// parser.
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <llvm/ADT/MapVector.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/GlobalAlias.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/IntrinsicInst.h>
#include <optional>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Operator.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Pass.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/MathExtras.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/IPO/GlobalDCE.h>
#include <llvm/Transforms/IPO/Internalize.h>
#include <llvm/Transforms/Utils/Local.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace llvm;
using S = std::string;
static cl::opt<S> Input(cl::Positional, cl::Required,
                        cl::desc("input .ll or .bc"));
static cl::opt<S> Output("o", cl::init("-"), cl::desc("output Symphony .asm"));
static cl::opt<S> Entry("entry", cl::init("main"));
static cl::opt<unsigned> StackTop("stack-top", cl::init(0x1000000));
static cl::opt<unsigned> CodeBase("code-base", cl::init(0));
static cl::opt<unsigned> VAddrOffset("vaddr-offset", cl::init(0));
static cl::opt<unsigned> UserReturnVector("user-return-vector", cl::init(0),
                                          cl::desc("address of the board's user-return gate"));
static cl::opt<S> ExceptionHandler("exception-handler",
                                    cl::desc("emit a low-memory jump to this C exception handler"));
static cl::opt<unsigned> DataBase("data-base", cl::init(0x10000));
static cl::opt<bool> ClearBSS("clear-bss", cl::desc("clear zero-initialized globals before entry"));
static cl::opt<bool> FlatUser("flat-user", cl::desc("emit a Symphony Linux bFLT user program"));
static cl::opt<bool> ElfUser("elf-user", cl::desc("emit a Symphony Linux ELF user program"));
static cl::opt<bool> CondJmpReg("cond-jmp-reg",
                                cl::desc("emit register-target conditional jumps (je r11) instead of @112 gate"));
static cl::opt<bool> FlatExternalTls("flat-external-tls",
                                    cl::desc("let the bFLT C entry install its own TLS block"));
static cl::opt<S> InitialStack("initial-stack", cl::desc("use this writable global as the startup stack"));
static cl::opt<S> ImageEnd("image-end-symbol", cl::desc("bind this symbol after static data and BSS"));
static cl::opt<S> TextBounds("text-bounds", cl::desc("bind normal text start:stop symbols"));
static cl::opt<S> InitTextBounds("init-text-bounds", cl::desc("bind .init.text start:stop symbols"));
static cl::list<S> TextSectionBounds(
    "text-section-bounds", cl::desc("group functions in a section: section:start:stop"));
static cl::opt<S> InitBounds("init-bounds", cl::desc("bind the page-aligned reclaimable init start:stop symbols"));
static cl::opt<S> ReadOnlyBounds("rodata-bounds", cl::desc("bind read-only data start:stop symbols"));
static cl::opt<S> DataBounds("data-bounds", cl::desc("bind initialized writable data start:stop symbols"));
static cl::opt<S> BssBounds("bss-bounds", cl::desc("bind zero-initialized writable data start:stop symbols"));
static cl::list<S> SectionBoundOptions(
    "section-bounds", cl::desc("lay out sections in order: section[,section]:start:stop (use - for no symbol)"));
static cl::list<S> DataAliases(
    "data-alias", cl::desc("bind an external symbol to an object's bytes: symbol:object:offset"));

struct SectionRule {
  SmallVector<StringRef, 2> sections;
  StringRef start;
  StringRef stop;
};

struct SectionBounds {
  const GlobalVariable *start = nullptr;
  const GlobalVariable *stop = nullptr;
  explicit operator bool() const { return start || stop; }
};

static SectionBounds resolveBounds(const Module &module, StringRef start,
                                   StringRef stop) {
  auto boundary = [&](StringRef name) -> const GlobalVariable * {
    if (name == "-")
      return nullptr;
    auto *symbol = module.getNamedGlobal(name);
    return symbol && symbol->isDeclaration() && !symbol->getAddressSpace() &&
                   !symbol->isThreadLocal() ? symbol : nullptr;
  };
  return {boundary(start), boundary(stop)};
}

static SectionBounds automaticBounds(const Module &module, StringRef section) {
  if (section.empty() || std::isdigit(static_cast<unsigned char>(section.front())) ||
      !llvm::all_of(section, [](unsigned char c) { return std::isalnum(c) || c == '_'; }))
    return {};
  return resolveBounds(module, ("__start_" + section).str(),
                       ("__stop_" + section).str());
}

static S str(const Value *v) {
  S s;
  raw_string_ostream o(s);
  v->print(o);
  return s;
}
[[noreturn]] static void fail(const S &s) { throw std::runtime_error(s); }
static uint64_t aligned(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }
static bool scalar(Type *t) {
  return t->isPointerTy() ||
         (t->isIntegerTy() && t->getIntegerBitWidth() <= 32);
}
static bool singleWordArray(Type *t) {
  auto *array = dyn_cast<ArrayType>(t);
  return array && array->getNumElements() == 1 &&
         array->getElementType()->isIntegerTy(32);
}
static unsigned arrayWords(Type *type) {
  auto *array = dyn_cast<ArrayType>(type);
  if (!array || singleWordArray(type) || !array->getNumElements())
    return 0;
  Type *element = array->getElementType();
  if (!element->isIntegerTy(32) && !element->isIntegerTy(64))
    return 0;
  unsigned words = element->getIntegerBitWidth() / 32;
  if (array->getNumElements() > 16000 / words)
    fail("integer array exceeds frame or argument limit");
  return array->getNumElements() * words;
}
static unsigned width(Type *t) {
  if (singleWordArray(t))
    return 32;
  if (t->isPointerTy()) {
    if (t->getPointerAddressSpace())
      fail("nonzero pointer address space is unsupported");
    return 32;
  }
  if (!scalar(t))
    fail(
        "only scalar integers up to 32 bits and 32-bit pointers are supported");
  return t->getIntegerBitWidth();
}
static bool wideScalar(Type *t) {
  return t->isIntegerTy(64) || t->isDoubleTy();
}
static void storageType(Type *t) {
  if (wideScalar(t))
    return;
  if (scalar(t)) {
    width(t);
    return;
  }
  if (auto *a = dyn_cast<ArrayType>(t)) {
    storageType(a->getElementType());
    return;
  }
  if (auto *s = dyn_cast<StructType>(t)) {
    if (s->isOpaque())
      fail("opaque aggregate storage is unsupported");
    for (auto *e : s->elements())
      storageType(e);
    return;
  }
  fail("storage supports only integers up to 32 bits or i64, pointers, arrays and structs");
}
static unsigned memoryWidth(Type *t) {
  unsigned w = width(t);
  if (w == 1)
    return 8;
  if (w != 8 && w != 16 && w != 32)
    fail("memory integer width must be i1/i8/i16/i32");
  return w;
}

struct ArgumentLayout {
  SmallVector<unsigned, 8> firstWord;
  unsigned words = 0;
};

static ArgumentLayout arguments(ArrayRef<Type *> types, size_t fixedCount) {
  ArgumentLayout layout;
  for (auto [index, param] : llvm::enumerate(types)) {
    // Unnamed arguments start on the stack, even with free argument registers.
    if (index == fixedCount)
      layout.words = std::max(6u, layout.words);
    unsigned array = arrayWords(param);
    if (array) {
      // Pass aggregate values contiguously in their own stack area.
      layout.words = std::max(6u, layout.words);
      if (param->getArrayElementType()->isIntegerTy(64))
        layout.words = alignTo(layout.words, 2);
      layout.firstWord.push_back(layout.words);
      layout.words += array;
      continue;
    }
    bool wide = wideScalar(param);
    if (wide)
      layout.words = alignTo(layout.words, 2);
    else
      width(param);
    layout.firstWord.push_back(layout.words);
    layout.words += wide ? 2 : 1;
  }
  if (layout.words > 16000)
    fail("too many argument words");
  return layout;
}

class Backend {
  Module &M;
  const DataLayout &DL;
  std::ostringstream O;
  std::map<const GlobalValue *, uint32_t> addresses;
  std::map<const GlobalVariable *, S> codeSymbols;
  std::map<const Function *, S> functions;
  std::map<const BasicBlock *, S> blocks;
  std::map<S, uint32_t> codeAddresses;
  struct AddressFixup {
    size_t offset;
    S label;
    unsigned shift;
    uint32_t mask = 0xffff;
    const Constant *expression = nullptr;
  };
  std::vector<AddressFixup> addressFixups;
  std::vector<uint32_t> flatRelocations;
  std::map<const GlobalVariable *, uint32_t> tlsOffsets;
  uint32_t tlsTemplate = 0, tlsDataSize = 0, tlsSize = 0;
  const std::array<S, 10> conditions = {
      "je", "jne", "jb", "jae", "jbe", "ja", "jl", "jge", "jle", "jg"};
  std::map<const Value *, unsigned> slots;
  std::map<const Value *, S> valueRegisters;
  std::map<const AllocaInst *, unsigned> objects;
  std::map<const PHINode *, unsigned> phiTemps;
  std::map<const CallBase *, std::vector<S>> callSavedRegisters;
  std::map<S, unsigned> callSaveSlots;
  std::vector<uint8_t> data;
  unsigned serial = 0, frame = 0, codeSize = 0;
  bool framePointer = true;
  uint64_t dataEnd;
  uint64_t initialStackBytes = 0;
  unsigned varargsOffset = 0;
  static constexpr unsigned TlsAlignment = 64;
  S fresh(const S &p) { return "__sym_" + p + "_" + std::to_string(serial++); }
  void label(const S &s) {
    codeAddresses[s] = codeSize;
    O << s << ":\n";
  }
  bool linuxUser() const { return FlatUser || ElfUser; }
  bool wideCode() const { return linuxUser() || DataBase > 65536 || VAddrOffset != 0; }
  void startTls() {
    // mmap2(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0).
    imm("r1", 222);
    imm("r2", 0);
    imm("r3", tlsSize);
    imm("r4", 3);
    imm("r5", 0x22);
    imm("r6", UINT32_MAX);
    imm("r7", 0);
    emit("trap");
    emit("cmp r1, 0");
    emit("jle __sym_tls_start_failed");
    emit("mov r8, r1");
    if (tlsDataSize) {
      imm("r2", tlsTemplate);
      if (FlatUser)
        emit("add r2, r2, r10");
      imm("r3", tlsDataSize);
      label("__sym_tls_copy");
      emit("load_8 r4, [r2]");
      emit("store_8 [r1], r4");
      emit("add r1, r1, 1");
      emit("add r2, r2, 1");
      emit("sub r3, r3, 1");
      emit("cmp r3, 0");
      emit("jne __sym_tls_copy");
    }
    emit("mov r2, r8");
    imm("r1", 244); // __NR_symphony_set_thread_area
    emit("trap");
    emit("cmp r1, 0");
    emit("jne __sym_tls_start_failed");
  }
  void emitRaw(const S &s) {
    O << "    " << s << '\n';
    S op = s.substr(0, s.find(' '));
    codeSize += op == "call"                    ? 20
                : op == "ret"                   ? 12
                : (op == "push" || op == "pop") ? 8
                                                : 4;
    if (codeSize - VAddrOffset > DataBase)
      fail("code overlaps data; increase --data-base");
  }
  void codeAddress(const S &reg, const S &target) {
    if (!wideCode()) {
      emitRaw("mov " + reg + ", " + target);
      return;
    }
    S high = "mov " + reg + ", ";
    addressFixups.push_back({size_t(O.tellp()) + 4 + high.size(), target, 16});
    emitRaw(high + "0");
    emitRaw("lsl " + reg + ", " + reg + ", 16");
    S low = "or " + reg + ", " + reg + ", ";
    addressFixups.push_back({size_t(O.tellp()) + 4 + low.size(), target, 0});
    emitRaw(low + "0");
    if (FlatUser)
      emitRaw("add " + reg + ", " + reg + ", r10");
  }
  void codeAddressWord(const S &target) {
    addressFixups.push_back({size_t(O.tellp()) + 4, target, 0, 0xffffffff});
    O << "U32 0\n";
    codeSize += 4;
    if (codeSize - VAddrOffset > DataBase)
      fail("code overlaps data; increase --data-base");
  }
  void deferredImmediate(const S &reg, const Constant *expression) {
    S high = "mov " + reg + ", ";
    addressFixups.push_back({size_t(O.tellp()) + 4 + high.size(), {}, 16, 0xffff, expression});
    emitRaw(high + "0");
    emitRaw("lsl " + reg + ", " + reg + ", 16");
    S low = "or " + reg + ", " + reg + ", ";
    addressFixups.push_back({size_t(O.tellp()) + 4 + low.size(), {}, 0, 0xffff, expression});
    emitRaw(low + "0");
    if (FlatUser && flatRelative(expression))
      emitRaw("add " + reg + ", " + reg + ", r10");
  }
  void emit(const S &s) {
    if (wideCode()) {
      auto split = s.find(' ');
      S op = s.substr(0, split);
      S target = split == S::npos ? S() : s.substr(split + 1);
      if (target.compare(0, 6, "__sym_") == 0) {
        if (op == "jmp" || op == "call") {
          codeAddress("r11", target);
          if (op == "call") {
            emitRaw("counter r12");
            emitRaw("add r12, r12, 20");
            emitRaw("push r12");
          }
          emitRaw("jmp r11");
          return;
        }
        if (llvm::is_contained(conditions, op)) {
          codeAddress("r11", target);
          if (CondJmpReg) {
            emitRaw(op + " r11");
            return;
          }
          // Only immediate branches can test flags. The low-memory stub
          // forwards a taken branch to the full address in r11.
          emitRaw(op + ((FlatUser || VAddrOffset) ? " 112" : " __sym_far_taken"));
          return;
        }
      }
    }
    emitRaw(s);
  }
  void imm(const S &r, uint32_t n) {
    if (n <= 65535)
      emit("mov " + r + ", " + std::to_string(n));
    else {
      emit("mov " + r + ", " + std::to_string(n >> 16));
      emit("lsl " + r + ", " + r + ", 16");
      if (n & 65535)
        emit("or " + r + ", " + r + ", " + std::to_string(n & 65535));
    }
  }
  void normalize(const S &r, unsigned w) {
    if (w == 32)
      return;
    if (w <= 16)
      emit("and " + r + ", " + r + ", " + std::to_string((1u << w) - 1));
    else {
      emit("lsl " + r + ", " + r + ", " + std::to_string(32 - w));
      emit("lsr " + r + ", " + r + ", " + std::to_string(32 - w));
    }
  }
  void sign(const S &r, unsigned w) {
    if (w == 32)
      return;
    emit("lsl " + r + ", " + r + ", " + std::to_string(32 - w));
    emit("asr " + r + ", " + r + ", " + std::to_string(32 - w));
  }
  void frameAddress(const S &r, int offset) {
    S operand = std::to_string(std::abs(offset));
    if (std::abs(offset) > 65535) {
      imm(r, std::abs(offset));
      operand = r;
    }
    emit(S(offset < 0 ? "sub " : "add ") + r + ", r13, " + operand);
  }
  void saveAt(unsigned offset, const S &r) {
    frameAddress("r12", -int(offset));
    emit("store_32 [r12], " + r);
  }
  void save(const Value *v, const S &r = "r1") {
    if (v->use_empty())
      return;
    normalize(r, width(v->getType()));
    auto reg = valueRegisters.find(v);
    if (reg != valueRegisters.end()) {
      if (r != reg->second)
        emit("mov " + reg->second + ", " + r);
    } else {
      saveAt(slots.at(v), r);
    }
  }
  uint32_t constant(const Constant *c) {
    if (auto *i = dyn_cast<ConstantInt>(c)) {
      width(i->getType());
      return uint32_t(i->getZExtValue());
    }
    if (isa<ConstantPointerNull>(c) || isa<UndefValue>(c) ||
        isa<ConstantAggregateZero>(c))
      return 0;
    if (singleWordArray(c->getType())) {
      if (auto *member = c->getAggregateElement(0u))
        return constant(member);
      fail("unsupported single-word array constant: " + str(c));
    }
    if (auto *alias = dyn_cast<GlobalAlias>(c))
      return constant(alias->getAliasee());
    if (auto *block = dyn_cast<BlockAddress>(c))
      return codeAddresses.at(blocks.at(block->getBasicBlock()));
    if (auto *g = dyn_cast<GlobalVariable>(c); g && codeSymbols.count(g))
      return codeAddresses.at(codeSymbols.at(g));
    if (auto *g = dyn_cast<GlobalValue>(c)) {
      if (addresses.count(g))
        return addresses.at(g);
      if (auto *f = dyn_cast<Function>(g);
          f && functions.count(f) && codeAddresses.count(functions.at(f)))
        return codeAddresses.at(functions.at(f));
      if (g->hasExternalWeakLinkage() && g->isDeclaration())
        return 0;
      fail("unresolved or non-data constant: " + str(c));
    }
    if (auto *e = dyn_cast<ConstantExpr>(c)) {
      if (e->getOpcode() == Instruction::Add || e->getOpcode() == Instruction::Sub) {
        unsigned bits = width(e->getType());
        uint32_t left = constant(e->getOperand(0));
        uint32_t right = constant(e->getOperand(1));
        uint32_t result = e->getOpcode() == Instruction::Add ? left + right : left - right;
        return bits == 32 ? result : result & ((1u << bits) - 1);
      }
      if (e->getOpcode() == Instruction::GetElementPtr) {
        APInt off(32, 0);
        if (!cast<GEPOperator>(e)->accumulateConstantOffset(DL, off))
          fail("nonconstant global GEP");
        return constant(cast<Constant>(e->getOperand(0))) +
               uint32_t(off.getZExtValue());
      }
      if (e->isCast()) {
        uint32_t n = constant(cast<Constant>(e->getOperand(0)));
        unsigned src = width(e->getOperand(0)->getType()),
                 dst = width(e->getType());
        if (e->getOpcode() == Instruction::SExt && src < 32 &&
            (n & (1u << (src - 1))))
          n |= ~((1u << src) - 1);
        return dst == 32 ? n : n & ((1u << dst) - 1);
      }
    }
    fail("unsupported constant: " + str(c));
  }
  bool hasCodeSymbol(const Constant *value) const {
    if (isa<BlockAddress>(value))
      return true;
    if (auto *g = dyn_cast<GlobalVariable>(value))
      return codeSymbols.count(g);
    if (auto *alias = dyn_cast<GlobalAlias>(value))
      return hasCodeSymbol(alias->getAliasee());
    if (auto *expr = dyn_cast<ConstantExpr>(value))
      return llvm::any_of(expr->operands(), [&](const Use &operand) {
        return hasCodeSymbol(cast<Constant>(operand.get()));
      });
    return false;
  }
  int flatBaseTerms(const Constant *value, unsigned runtimeWidth = 32) const {
    if (auto *alias = dyn_cast<GlobalAlias>(value))
      return flatBaseTerms(alias->getAliasee(), runtimeWidth);
    if (auto *global = dyn_cast<GlobalVariable>(value); global && global->isThreadLocal())
      fail("TLS address cannot be stored as an image relocation: " + str(value));
    if (auto *global = dyn_cast<GlobalValue>(value);
        global && global->hasExternalWeakLinkage() && global->isDeclaration() &&
        (!isa<GlobalVariable>(global) ||
         (!codeSymbols.count(cast<GlobalVariable>(global)) &&
          addresses.at(global) == 0)))
      return 0;
    if (isa<GlobalValue, BlockAddress>(value))
      return 1;
    auto *expr = dyn_cast<ConstantExpr>(value);
    if (!expr)
      return 0;
    int lhs = flatBaseTerms(expr->getOperand(0), runtimeWidth);
    if (expr->isCast() && lhs && width(expr->getType()) < runtimeWidth)
      fail("bFLT address cast narrows an image reference: " + str(value));
    if (expr->isCast() || isa<GEPOperator>(expr))
      return lhs;
    if (expr->getOpcode() == Instruction::Add)
      return lhs + flatBaseTerms(expr->getOperand(1), runtimeWidth);
    if (expr->getOpcode() == Instruction::Sub)
      return lhs - flatBaseTerms(expr->getOperand(1), runtimeWidth);
    fail("unsupported bFLT address expression: " + str(value));
  }
  bool flatRelative(const Constant *value) const {
    int terms = flatBaseTerms(value);
    if (terms != 0 && (terms != 1 || width(value->getType()) != 32))
      fail("bFLT address must be a single full-width image reference: " + str(value));
    return terms == 1;
  }
  std::optional<uint32_t> tlsOffset(const Constant *value) const {
    if (auto *alias = dyn_cast<GlobalAlias>(value))
      return tlsOffset(alias->getAliasee());
    if (auto *global = dyn_cast<GlobalVariable>(value); global && global->isThreadLocal()) {
      auto found = tlsOffsets.find(global);
      if (found == tlsOffsets.end())
        fail("unresolved TLS variable: " + global->getName().str());
      return found->second;
    }
    if (auto *expr = dyn_cast<ConstantExpr>(value); expr &&
        (expr->isCast() || isa<GEPOperator>(expr))) {
      auto offset = tlsOffset(expr->getOperand(0));
      if (offset && expr->isCast() && width(expr->getType()) != 32)
        fail("TLS address cast narrows a thread reference: " + str(value));
      if (offset && isa<GEPOperator>(expr)) {
        APInt delta(32, 0);
        if (!cast<GEPOperator>(expr)->accumulateConstantOffset(DL, delta))
          fail("nonconstant TLS GEP");
        *offset += uint32_t(delta.getZExtValue());
      }
      return offset;
    }
    return std::nullopt;
  }
  void load(const Value *v, const S &r) {
    auto reg = valueRegisters.find(v);
    if (reg != valueRegisters.end()) {
      if (r != reg->second)
        emit("mov " + r + ", " + reg->second);
      return;
    }
    if (auto *f = dyn_cast<Function>(v->stripPointerCastsAndAliases())) {
      if (f->hasExternalWeakLinkage() && f->isDeclaration()) {
        imm(r, 0);
        return;
      }
      if (!functions.count(f))
        fail("address of external function: " + f->getName().str());
      codeAddress(r, functions.at(f));
      return;
    }
    if (auto *c = dyn_cast<Constant>(v); c && hasCodeSymbol(c)) {
      deferredImmediate(r, c);
      return;
    }
    if (auto *c = dyn_cast<Constant>(v); linuxUser() && c) {
      if (auto offset = tlsOffset(c)) {
        imm(r, *offset);
        emit("add " + r + ", " + r + ", r9");
        return;
      }
      if (FlatUser) {
        unsigned bits = width(c->getType());
        int terms = flatBaseTerms(c, bits);
        if (terms) {
          if (terms != 1 && terms != -1)
            fail("unsupported runtime bFLT base coefficient: " + str(c));
          imm(r, constant(c));
          emit(S(terms > 0 ? "add " : "sub ") + r + ", " + r + ", r10");
          normalize(r, bits);
          return;
        }
      }
    }
    if (auto *e = dyn_cast<ConstantExpr>(v); e && e->isCast()) {
      unsigned src = width(e->getOperand(0)->getType());
      unsigned dst = width(e->getType());
      load(e->getOperand(0), r);
      if (e->getOpcode() == Instruction::SExt)
        sign(r, src);
      normalize(r, dst);
      return;
    }
    if (auto *c = dyn_cast<Constant>(v)) {
      imm(r, constant(c));
      return;
    }
    auto it = slots.find(v);
    if (it == slots.end())
      fail("no value slot: " + str(v));
    frameAddress("r12", -int(it->second));
    emit("load_32 " + r + ", [r12]");
  }
  S operandRegister(const Value *v, const S &scratch) {
    auto reg = valueRegisters.find(v);
    if (reg != valueRegisters.end())
      return reg->second;
    load(v, scratch);
    return scratch;
  }
  void initialize(const Constant *c, Type *t, uint64_t offset) {
    if (isa<ConstantAggregateZero>(c) || isa<UndefValue>(c))
      return;
    if (scalar(t) || wideScalar(t)) {
      unsigned bytes = DL.getTypeStoreSize(t).getFixedValue();
      uint64_t n;
      if (t->isDoubleTy()) {
        auto *value = dyn_cast<ConstantFP>(c);
        if (!value)
          fail("unsupported double initializer: " + str(c));
        n = value->getValueAPF().bitcastToAPInt().getZExtValue();
      } else if (t->isIntegerTy(64)) {
        auto *value = dyn_cast<ConstantInt>(c);
        if (!value)
          fail("unsupported i64 initializer: " + str(c));
        n = value->getZExtValue();
      } else {
        n = constant(c);
      }
      if (FlatUser && flatRelative(c)) {
        if (n == 0 || n > dataEnd)
          fail("bFLT relocation points outside the image: " + str(c));
        flatRelocations.push_back(DataBase + offset);
      }
      for (unsigned i = 0; i < bytes; ++i)
        data.at(offset + i) = uint8_t(n >> (8 * (bytes - 1 - i)));
      return;
    }
    if (auto *a = dyn_cast<ArrayType>(t)) {
      uint64_t stride =
          DL.getTypeAllocSize(a->getElementType()).getFixedValue();
      for (uint64_t i = 0; i < a->getNumElements(); ++i)
        initialize(c->getAggregateElement(unsigned(i)), a->getElementType(),
                   offset + i * stride);
      return;
    }
    if (auto *s = dyn_cast<StructType>(t)) {
      auto *layout = DL.getStructLayout(s);
      for (unsigned i = 0; i < s->getNumElements(); ++i)
        initialize(c->getAggregateElement(i), s->getElementType(i),
                   offset + layout->getElementOffset(i));
      return;
    }
    fail("unsupported global initializer: " + str(c));
  }
  unsigned allocate(uint64_t size, uint64_t align = 4) {
    // r13 is 8-byte aligned; downward allocations keep both base and objects
    // aligned.
    uint64_t end = aligned(uint64_t(frame) + size, align);
    uint64_t limit = initialStackBytes
                         ? initialStackBytes
                         : (uint64_t(VAddrOffset) + StackTop) - dataEnd;
    if (!wideCode())
      limit = initialStackBytes ? std::min<uint64_t>(limit, 65520) : 65520;
    if (end > limit || align > 8)
      fail("frame exceeds available stack space or requires alignment greater than 8");
    frame = unsigned(end);
    return frame;
  }
  S location(const Value *v) const {
    auto reg = valueRegisters.find(v);
    if (reg != valueRegisters.end())
      return reg->second;
    auto slot = slots.find(v);
    return slot == slots.end() ? "" : "stack" + std::to_string(slot->second);
  }
  using Copies = std::vector<const PHINode *>;
  std::pair<Copies, Copies> orderCopies(const BasicBlock *from,
                                        const BasicBlock *to) const {
    Copies pending, ordered;
    for (const auto &p : to->phis()) {
      if (p.use_empty())
        continue;
      S src = location(p.getIncomingValueForBlock(from));
      if (!src.empty() && src == location(&p))
        continue;
      pending.push_back(&p);
    }
    while (!pending.empty()) {
      auto safe =
          std::find_if(pending.begin(), pending.end(), [&](const PHINode *p) {
            S dest = location(p);
            return std::none_of(
                pending.begin(), pending.end(), [&](const PHINode *q) {
                  return q != p &&
                         location(q->getIncomingValueForBlock(from)) == dest;
                });
          });
      if (safe == pending.end())
        break;
      ordered.push_back(*safe);
      pending.erase(safe);
    }
    return {ordered, pending};
  }
  void edge(const BasicBlock *from, const BasicBlock *to) {
    auto [ordered, cyclic] = orderCopies(from, to);
    for (auto *p : ordered) {
      auto *value = p->getIncomingValueForBlock(from);
      if (wideScalar(p->getType())) {
        loadWide(value, "r1", "r2");
        saveWide(*p);
      } else {
        save(p, operandRegister(value, "r1"));
      }
    }
    // A cycle can involve physical registers even when its SSA values are
    // different. Stage the remaining copies before overwriting any source.
    for (auto *p : cyclic) {
      auto *value = p->getIncomingValueForBlock(from);
      unsigned slot = phiTemps.at(p);
      if (wideScalar(p->getType())) {
        loadWide(value, "r1", "r2");
        saveWideAt(slot);
      } else {
        load(value, "r1");
        saveAt(slot, "r1");
      }
    }
    for (auto *p : cyclic) {
      unsigned slot = phiTemps.at(p);
      if (wideScalar(p->getType())) {
        loadWideAt(slot, "r1", "r2");
        saveWide(*p);
      } else {
        frameAddress("r12", -int(slot));
        emit("load_32 r1, [r12]");
        save(p);
      }
    }
    emit("jmp " + blocks.at(to));
  }
  void binary(const BinaryOperator &i) {
    unsigned w = width(i.getType());
    S op;
    switch (i.getOpcode()) {
    case Instruction::Add:
      op = "add";
      break;
    case Instruction::Sub:
      op = "sub";
      break;
    case Instruction::Mul:
      op = "mul";
      break;
    case Instruction::UDiv:
      op = "div";
      break;
    case Instruction::URem:
      op = "mod";
      break;
    case Instruction::And:
      op = "and";
      break;
    case Instruction::Or:
      op = "or";
      break;
    case Instruction::Xor:
      op = "xor";
      break;
    case Instruction::Shl:
      op = "lsl";
      break;
    case Instruction::LShr:
      op = "lsr";
      break;
    case Instruction::AShr:
      op = "asr";
      break;
    case Instruction::SDiv:
    case Instruction::SRem: {
      load(i.getOperand(0), "r1");
      load(i.getOperand(1), "r2");
      sign("r1", w);
      sign("r2", w);
      emit("asr r3, r1, 31");
      emit("asr r4, r2, 31");
      emit("xor r1, r1, r3");
      emit("sub r1, r1, r3");
      emit("xor r2, r2, r4");
      emit("sub r2, r2, r4");
      emit(S(i.getOpcode() == Instruction::SDiv ? "div" : "mod") +
           " r1, r1, r2");
      if (i.getOpcode() == Instruction::SDiv)
        emit("xor r3, r3, r4");
      emit("xor r1, r1, r3");
      emit("sub r1, r1, r3");
      save(&i);
      return;
    }
    default:
      fail("unsupported binary: " + str(&i));
    }
    const Value *lhs = i.getOperand(0), *rhs = i.getOperand(1);
    if (i.isCommutative() && isa<ConstantInt>(lhs) && !isa<ConstantInt>(rhs))
      std::swap(lhs, rhs);
    S left;
    if (i.getOpcode() == Instruction::AShr && w < 32) {
      load(lhs, "r1");
      sign("r1", w);
      left = "r1";
    } else
      left = operandRegister(lhs, "r1");
    S result = valueRegisters.count(&i) ? valueRegisters.at(&i) : "r1";
    auto *c = dyn_cast<ConstantInt>(rhs);
    if (c) {
      uint32_t n = constant(c);
      if (i.isShift())
        n &= 31;
      if ((op == "mul" || op == "div" || op == "mod") && isPowerOf2_32(n)) {
        if (op == "mod") {
          if (n - 1 <= 65535)
            emit("and " + result + ", " + left + ", " + std::to_string(n - 1));
          else {
            imm("r2", n - 1);
            emit("and " + result + ", " + left + ", r2");
          }
        } else if (n != 1) {
          emit(S(op == "mul" ? "lsl" : "lsr") + " " + result + ", " + left +
               ", " + std::to_string(Log2_32(n)));
        } else {
          save(&i, left);
          return;
        }
        save(&i, result);
        return;
      }
      if (n <= 65535) {
        emit(op + " " + result + ", " + left + ", " + std::to_string(n));
        save(&i, result);
        return;
      }
    }
    S right = operandRegister(rhs, "r2");
    // LLVM can speculate a shift past its valid range when the result is
    // discarded. Keep that poison value from faulting on Symphony.
    if (i.isShift() && w > 5) {
      emit("and r2, " + right + ", 31");
      right = "r2";
    }
    emit(op + " " + result + ", " + left + ", " + right);
    save(&i, result);
  }
  static bool branchCompare(const ICmpInst &i) {
    auto *b = dyn_cast_or_null<CondBrInst>(i.getNextNode());
    return !i.getOperand(0)->getType()->isIntegerTy(64) &&
           i.hasOneUse() && b && b->getCondition() == &i;
  }
  S compareFlags(const ICmpInst &i) {
    S left, right;
    if (i.isSigned()) {
      unsigned w = width(i.getOperand(0)->getType());
      // Sign extension must not overwrite a live source register.
      if (w < 32) {
        load(i.getOperand(0), "r1");
        load(i.getOperand(1), "r2");
        sign("r1", w);
        sign("r2", w);
        left = "r1";
        right = "r2";
      }
    }
    if (left.empty()) {
      left = operandRegister(i.getOperand(0), "r1");
      right = operandRegister(i.getOperand(1), "r2");
    }
    emit("cmp " + left + ", " + right);
    return compareJump(i.getPredicate());
  }
  static S compareJump(CmpInst::Predicate predicate) {
    switch (predicate) {
    case CmpInst::ICMP_EQ:
      return "je";
    case CmpInst::ICMP_NE:
      return "jne";
    case CmpInst::ICMP_ULT:
      return "jb";
    case CmpInst::ICMP_ULE:
      return "jbe";
    case CmpInst::ICMP_UGT:
      return "ja";
    case CmpInst::ICMP_UGE:
      return "jae";
    case CmpInst::ICMP_SLT:
      return "jl";
    case CmpInst::ICMP_SLE:
      return "jle";
    case CmpInst::ICMP_SGT:
      return "jg";
    case CmpInst::ICMP_SGE:
      return "jge";
    default:
      fail("unsupported comparison");
    }
  }
  void compare(const ICmpInst &i) {
    if (branchCompare(i))
      return;
    S yes = fresh("cmp_yes"), done = fresh("cmp_done");
    if (i.getOperand(0)->getType()->isIntegerTy(64)) {
      S low = fresh("cmp_low"), no = fresh("cmp_no");
      loadWide(i.getOperand(0), "r1", "r2");
      loadWide(i.getOperand(1), "r3", "r4");
      emit("cmp r1, r3");
      emit("je " + low);
      emit(compareJump(i.getPredicate()) + " " + yes);
      emit("jmp " + no);
      label(low);
      emit("cmp r2, r4");
      emit(compareJump(i.getUnsignedPredicate()) + " " + yes);
      label(no);
    } else {
      emit(compareFlags(i) + " " + yes);
    }
    imm("r1", 0);
    emit("jmp " + done);
    label(yes);
    imm("r1", 1);
    label(done);
    save(&i);
  }
  void gep(const GetElementPtrInst &i) {
    SmallMapVector<Value *, APInt, 4> vars;
    APInt off(32, 0);
    if (!cast<GEPOperator>(&i)->collectOffset(DL, 32, vars, off))
      fail("unsupported GEP: " + str(&i));
    load(i.getPointerOperand(), "r1");
    if (!off.isZero()) {
      imm("r2", uint32_t(off.getZExtValue()));
      emit("add r1, r1, r2");
    }
    for (auto &kv : vars) {
      if (kv.first->getType()->isIntegerTy(64)) {
        loadWide(kv.first, "r3", "r2");
      } else {
        load(kv.first, "r2");
        sign("r2", width(kv.first->getType()));
      }
      uint32_t stride = uint32_t(kv.second.getZExtValue());
      if (stride != 1) {
        if (isPowerOf2_32(stride))
          emit("lsl r2, r2, " + std::to_string(Log2_32(stride)));
        else if (stride <= 65535)
          emit("mul r2, r2, " + std::to_string(stride));
        else {
          imm("r3", stride);
          emit("mul r2, r2, r3");
        }
      }
      emit("add r1, r1, r2");
    }
    save(&i);
  }
  void memoryIntrinsic(const CallBase &i, bool set, bool move) {
    load(i.getArgOperand(0), "r1");
    load(i.getArgOperand(1), "r2");
    Value *length = i.getArgOperand(2);
    if (length->getType()->isIntegerTy(64)) {
      if (auto *size = dyn_cast<ConstantInt>(length)) {
        if (size->getValue().getActiveBits() > 32)
          fail("memory intrinsic length exceeds 32-bit address space");
        imm("r3", uint32_t(size->getZExtValue()));
      } else {
        loadWide(length, "r4", "r3");
        emit("cmp r4, 0");
        emit("jne __sym_trap");
      }
    } else {
      load(length, "r3");
    }
    S forward = fresh("mem_forward"), loop = fresh("mem_loop"),
      done = fresh("mem_done");
    emit("cmp r3, 0");
    emit("je " + done);
    if (move) {
      emit("cmp r1, r2");
      emit("jbe " + forward);
      emit("add r1, r1, r3");
      emit("add r2, r2, r3");
      S back = fresh("mem_back");
      label(back);
      emit("sub r1, r1, 1");
      emit("sub r2, r2, 1");
      emit("load_8 r4, [r2]");
      emit("store_8 [r1], r4");
      emit("sub r3, r3, 1");
      emit("cmp r3, 0");
      emit("jne " + back);
      emit("jmp " + done);
    }
    label(forward);
    label(loop);
    if (!set)
      emit("load_8 r4, [r2]");
    emit(S("store_8 [r1], ") + (set ? "r2" : "r4"));
    emit("add r1, r1, 1");
    if (!set)
      emit("add r2, r2, 1");
    emit("sub r3, r3, 1");
    emit("cmp r3, 0");
    emit("jne " + loop);
    label(done);
  }
  bool intrinsic(const CallBase &i, const Function &f) {
    auto id = f.getIntrinsicID();
    switch (id) {
    case Intrinsic::lifetime_start:
    case Intrinsic::lifetime_end:
    case Intrinsic::assume:
    case Intrinsic::experimental_noalias_scope_decl:
    case Intrinsic::dbg_declare:
    case Intrinsic::dbg_value:
    case Intrinsic::prefetch:
      return true;
    case Intrinsic::thread_pointer:
      if (!linuxUser())
        return false;
      emit("mov r1, r9");
      save(&i);
      return true;
    case Intrinsic::threadlocal_address: {
      auto *address = dyn_cast<Constant>(i.getArgOperand(0));
      if (!linuxUser() || !address || !tlsOffset(address))
        return false;
      load(address, "r1");
      save(&i);
      return true;
    }
    case Intrinsic::vastart:
      if (!varargsOffset)
        fail("va_start requires a variadic function frame");
      load(i.getArgOperand(0), "r1");
      frameAddress("r2", varargsOffset);
      emit("store_32 [r1], r2");
      return true;
    case Intrinsic::vacopy:
      load(i.getArgOperand(0), "r1");
      load(i.getArgOperand(1), "r2");
      emit("load_32 r2, [r2]");
      emit("store_32 [r1], r2");
      return true;
    case Intrinsic::vaend:
      return true;
    case Intrinsic::stacksave:
      emit("mov r1, sp");
      save(&i);
      return true;
    case Intrinsic::stackrestore:
      load(i.getArgOperand(0), "r1");
      emit("mov sp, r1");
      return true;
    case Intrinsic::returnaddress: {
      auto *depth = dyn_cast<ConstantInt>(i.getArgOperand(0));
      if (!depth || !depth->isZero())
        fail("only llvm.returnaddress at depth zero is supported");
      if (framePointer) {
        frameAddress("r12", 4);
        emit("load_32 r1, [r12]");
      } else {
        emit("load_32 r1, [sp]");
      }
      save(&i);
      return true;
    }
    case Intrinsic::ptrmask:
      if (!i.getType()->isPointerTy() ||
          !i.getArgOperand(1)->getType()->isIntegerTy(32))
        return false;
      load(i.getArgOperand(0), "r1");
      load(i.getArgOperand(1), "r2");
      emit("and r1, r1, r2");
      save(&i);
      return true;
    case Intrinsic::memcpy:
      memoryIntrinsic(i, false, false);
      return true;
    case Intrinsic::memmove:
      memoryIntrinsic(i, false, true);
      return true;
    case Intrinsic::memset:
      memoryIntrinsic(i, true, false);
      return true;
    case Intrinsic::expect:
      load(i.getArgOperand(0), "r1");
      save(&i);
      return true;
    case Intrinsic::fshl:
    case Intrinsic::fshr: {
      unsigned w = width(i.getType());
      bool left = id == Intrinsic::fshl;
      load(i.getArgOperand(left ? 0 : 1), "r1");
      load(i.getArgOperand(left ? 1 : 0), "r2");
      load(i.getArgOperand(2), "r3");
      if (isPowerOf2_32(w))
        emit("and r3, r3, " + std::to_string(w - 1));
      else
        emit("mod r3, r3, " + std::to_string(w));
      S done = fresh("funnel_done");
      emit("cmp r3, 0");
      emit("je " + done);
      imm("r4", w);
      emit("sub r4, r4, r3");
      emit(left ? "lsl r1, r1, r3" : "lsr r1, r1, r3");
      emit(left ? "lsr r2, r2, r4" : "lsl r2, r2, r4");
      emit("or r1, r1, r2");
      normalize("r1", w);
      label(done);
      save(&i);
      return true;
    }
    case Intrinsic::bswap: {
      unsigned bytes = width(i.getType()) / 8;
      load(i.getArgOperand(0), "r2");
      imm("r1", 0);
      for (unsigned n = 0; n < bytes; ++n) {
        if (n)
          emit("lsr r2, r2, 8");
        emit("and r3, r2, 255");
        if (unsigned shift = (bytes - n - 1) * 8)
          emit("lsl r3, r3, " + std::to_string(shift));
        emit("or r1, r1, r3");
      }
      save(&i);
      return true;
    }
    case Intrinsic::ctlz:
    case Intrinsic::cttz:
    case Intrinsic::ctpop:
    case Intrinsic::bitreverse: {
      unsigned w = width(i.getType());
      load(i.getArgOperand(0), "r2");
      imm("r1", 0);
      S loop = fresh("bit_loop"), done = fresh("bit_done");
      label(loop);
      if (id == Intrinsic::bitreverse) {
        imm("r3", w);
        S next = fresh("reverse_bit");
        label(next);
        emit("and r4, r2, 1");
        emit("lsl r1, r1, 1");
        emit("or r1, r1, r4");
        emit("lsr r2, r2, 1");
        emit("sub r3, r3, 1");
        emit("cmp r3, 0");
        emit("jne " + next);
      } else if (id == Intrinsic::ctpop) {
        emit("cmp r2, 0");
        emit("je " + done);
        emit("sub r3, r2, 1");
        emit("and r2, r2, r3");
        emit("add r1, r1, 1");
        emit("jmp " + loop);
      } else {
        emit("cmp r1, " + std::to_string(w));
        emit("je " + done);
        if (id == Intrinsic::ctlz)
          emit("lsr r3, r2, " + std::to_string(w - 1));
        else
          emit("and r3, r2, 1");
        emit("cmp r3, 0");
        emit("jne " + done);
        emit(id == Intrinsic::ctlz ? "lsl r2, r2, 1" : "lsr r2, r2, 1");
        normalize("r2", w);
        emit("add r1, r1, 1");
        emit("jmp " + loop);
      }
      label(done);
      save(&i);
      return true;
    }
    case Intrinsic::usub_sat: {
      load(i.getArgOperand(0), "r1");
      load(i.getArgOperand(1), "r2");
      S subtract = fresh("usub_sat"), done = fresh("usub_sat_done");
      emit("cmp r1, r2");
      emit("jae " + subtract);
      imm("r1", 0);
      emit("jmp " + done);
      label(subtract);
      emit("sub r1, r1, r2");
      label(done);
      save(&i);
      return true;
    }
    case Intrinsic::scmp:
    case Intrinsic::ucmp: {
      load(i.getArgOperand(0), "r1");
      load(i.getArgOperand(1), "r2");
      if (id == Intrinsic::scmp) {
        unsigned w = width(i.getArgOperand(0)->getType());
        sign("r1", w);
        sign("r2", w);
      }
      S less = fresh("threeway_less"), done = fresh("threeway_done");
      emit("cmp r1, r2");
      imm("r1", 0);
      emit("je " + done);
      emit(S(id == Intrinsic::scmp ? "jl " : "jb ") + less);
      imm("r1", 1);
      emit("jmp " + done);
      label(less);
      imm("r1", 0xffffffff);
      label(done);
      save(&i);
      return true;
    }
    case Intrinsic::smin:
    case Intrinsic::smax:
    case Intrinsic::umin:
    case Intrinsic::umax: {
      load(i.getArgOperand(0), "r1");
      load(i.getArgOperand(1), "r2");
      bool signedOp = id == Intrinsic::smin || id == Intrinsic::smax;
      bool minOp = id == Intrinsic::smin || id == Intrinsic::umin;
      if (signedOp) {
        sign("r1", width(i.getType()));
        sign("r2", width(i.getType()));
      }
      S done = fresh("minmax");
      emit("cmp r1, r2");
      emit(S(signedOp ? (minOp ? "jle" : "jge") : (minOp ? "jbe" : "jae")) +
           " " + done);
      emit("mov r1, r2");
      label(done);
      save(&i);
      return true;
    }
    case Intrinsic::abs: {
      load(i.getArgOperand(0), "r1");
      sign("r1", width(i.getType()));
      emit("asr r2, r1, 31");
      emit("xor r1, r1, r2");
      emit("sub r1, r1, r2");
      save(&i);
      return true;
    }
    default:
      return false;
    }
  }
  bool linuxJump(const CallBase &i, StringRef name) {
    bool saveContext = name == "symphony_linux_setjmp" ||
                       name == "setjmp" || name == "_setjmp";
    if ((saveContext && (i.arg_size() != 1 || !i.getType()->isIntegerTy(32))) ||
        (!saveContext && (i.arg_size() != 2 || !i.getType()->isVoidTy() ||
                          !i.getArgOperand(1)->getType()->isIntegerTy(32))) ||
        !i.getArgOperand(0)->getType()->isPointerTy())
      fail("invalid Linux nonlocal jump signature: " + name.str());
    load(i.getArgOperand(0), "r2");
    const std::array<StringRef, 4> saved = {"r7", "r8", "r13", "sp"};
    if (saveContext) {
      for (StringRef reg : saved) {
        emit("store_32 [r2], " + reg.str());
        emit("add r2, r2, 4");
      }
      S resume = fresh("setjmp_resume");
      codeAddress("r1", resume);
      emit("store_32 [r2], r1");
      imm("r1", 0);
      label(resume);
      save(&i);
    } else {
      load(i.getArgOperand(1), "r1");
      S nonzero = fresh("longjmp_nonzero");
      emit("cmp r1, 0");
      emit("jne " + nonzero);
      imm("r1", 1);
      label(nonzero);
      for (StringRef reg : saved) {
        emit("load_32 " + reg.str() + ", [r2]");
        emit("add r2, r2, 4");
      }
      emit("load_32 r12, [r2]");
      emit("jmp r12");
    }
    return true;
  }
  void linuxClone(const CallBase &i) {
    if (i.arg_size() != 7 || !i.getType()->isIntegerTy(32) ||
        !i.getArgOperand(2)->getType()->isIntegerTy(32))
      fail("invalid symphony_linux_clone signature");
    for (unsigned a : {0, 1, 3, 4, 5, 6})
      if (!i.getArgOperand(a)->getType()->isPointerTy())
        fail("symphony_linux_clone requires pointer operands");

    S child = fresh("clone_child"), exit = fresh("clone_exit"), done = fresh("clone_done");
    S invalid = fresh("clone_invalid"), parent = fresh("clone_parent");
    emit("push r8");
    load(i.getArgOperand(0), "r1");
    emit("cmp r1, 0");
    emit("je " + invalid);
    load(i.getArgOperand(1), "r3");
    emit("lsr r3, r3, 3");
    emit("lsl r3, r3, 3");
    emit("cmp r3, 0");
    emit("je " + invalid);
    emit("mov r11, r1");
    load(i.getArgOperand(2), "r2");
    load(i.getArgOperand(4), "r4");
    load(i.getArgOperand(5), "r5");
    load(i.getArgOperand(6), "r6");
    load(i.getArgOperand(3), "r12");
    emit("mov r8, r11");
    imm("r1", 220);
    emit("trap");
    emit("cmp r1, 0");
    emit("je " + child);
    label(parent);
    emit("pop r8");
    save(&i);
    emit("jmp " + done);

    label(child);
    // The child starts with the new stack supplied to Linux.
    emit("mov r13, zr");
    emit("mov r1, r12");
    codeAddress("r12", exit);
    emit("push r12");
    emit("jmp r8");
    label(exit);
    emit("mov r2, r1");
    imm("r1", 93);
    emit("trap");
    emit("jmp __sym_trap");
    label(invalid);
    imm("r1", uint32_t(-22)); // -EINVAL
    emit("jmp " + parent);
    label(done);
  }
  bool device(const CallBase &i, StringRef n) {
    if (linuxUser() && n == "symphony_linux_clone") {
      linuxClone(i);
      return true;
    }
    if (linuxUser() && (n == "symphony_linux_setjmp" || n == "symphony_linux_longjmp" ||
                        n == "setjmp" || n == "_setjmp" || n == "longjmp" || n == "_longjmp"))
      return linuxJump(i, n);
    if (linuxUser() && n == "symphony_linux_thread_pointer") {
      if (!i.arg_empty() || !i.getType()->isPointerTy())
        fail("invalid symphony_linux_thread_pointer signature");
      emit("mov r1, r9");
      save(&i);
      return true;
    }
    if (linuxUser() && (n == "symphony_linux_tls_template" ||
                        n == "symphony_linux_tls_data_size" ||
                        n == "symphony_linux_tls_size")) {
      bool pointer = n == "symphony_linux_tls_template";
      if (!i.arg_empty() || (pointer ? !i.getType()->isPointerTy() :
                                       !i.getType()->isIntegerTy(32)))
        fail("invalid static TLS accessor signature: " + n.str());
      imm("r1", pointer ? tlsTemplate :
                n == "symphony_linux_tls_data_size" ? tlsDataSize : tlsSize);
      if (FlatUser && pointer && tlsDataSize)
        emit("add r1, r1, r10");
      save(&i);
      return true;
    }
    if (linuxUser() && n == "symphony_linux_syscall") {
      if (i.arg_size() != 7 || !i.getType()->isIntegerTy(32))
        fail("invalid symphony_linux_syscall signature");
      for (unsigned a = 0; a < i.arg_size(); ++a) {
        if (!i.getArgOperand(a)->getType()->isIntegerTy(32))
          fail("Linux system call operands must be 32-bit words");
        load(i.getArgOperand(a), a == 6 ? "r11" : "r" + std::to_string(a + 1));
      }
      // A vfork child can reuse the parent's user stack before it resumes.
      // The exception frame preserves both registers across the trap.
      emit("mov r12, r7");
      emit("mov r7, r11");
      emit("trap");
      emit("mov r7, r12");
      save(&i);
      return true;
    }
    if (n == "symphony_return_to_user" && UserReturnVector) {
      if (i.arg_size() != 1 || !i.getType()->isVoidTy() ||
          !i.getArgOperand(0)->getType()->isPointerTy())
        fail("invalid symphony_return_to_user signature");
      load(i.getArgOperand(0), "r1");
      if (VAddrOffset) {
        imm("r11", VAddrOffset + UserReturnVector);
        emitRaw("jmp r11");
      } else {
        emit("jmp " + std::to_string(UserReturnVector));
      }
      return true;
    }
    unsigned count = 0;
    bool result = false;
    S inst;
    if (n == "symphony_keyboard") {
      inst = "keyboard";
      result = true;
    } else if (n == "symphony_read_event") {
      inst = "read_event";
      result = true;
    } else if (n == "symphony_set_events") {
      inst = "set_events";
      count = 1;
    } else if (n == "symphony_read_status") {
      inst = "rdctl";
      result = true;
    } else if (n == "symphony_write_status") {
      inst = "wrctl";
      count = 1;
    } else if (n == "symphony_read_badaddr") {
      inst = "rdctl_badaddr";
      result = true;
    } else if (n == "symphony_write_asid") {
      inst = "wrctl_asid";
      count = 1;
    } else if (n == "symphony_tlb_write") {
      inst = "tlb_write";
      count = 3;
    } else if (n == "symphony_in") {
      inst = "in";
      result = true;
    } else if (n == "symphony_time_low") {
      inst = "time_0";
      result = true;
    } else if (n == "symphony_time_high_cached") {
      inst = "time_1";
      result = true;
    } else if (n == "symphony_counter") {
      inst = "counter";
      result = true;
    } else if (n == "symphony_out") {
      inst = "out";
      count = 1;
    } else if (n == "symphony_screen") {
      inst = "screen";
      count = 2;
    } else if (n == "symphony_pload") {
      inst = "pload";
      count = 1;
      result = true;
    } else if (n == "symphony_pstore") {
      inst = "pstore";
      count = 2;
    } else
      return false;
    if (i.arg_size() != count ||
        (result ? !i.getType()->isIntegerTy(32) : !i.getType()->isVoidTy()))
      fail("invalid device function signature: " + n.str());
    for (unsigned a = 0; a < count; ++a) {
      if (width(i.getArgOperand(a)->getType()) != 32)
        fail("device operands must be 32 bits");
      load(i.getArgOperand(a), "r" + std::to_string(a + 1));
    }
    if (inst == "rdctl")
      emit("rdctl r1, STATUS");
    else if (inst == "wrctl")
      emit("wrctl STATUS, r1");
    else if (inst == "rdctl_badaddr")
      emit("rdctl r1, BADADDR");
    else if (inst == "wrctl_asid")
      emit("wrctl ASID, r1");
    else if (inst == "tlb_write") {
      emit("wrctl TLB_IDX, r1");
      emit("wrctl TLB_TAG, r2");
      emit("wrctl TLB_ENTRY, r3");
    } else if (inst == "screen")
      emit("screen r1, r2");
    else if (inst == "pload")
      emit("pload r1, [r1]");
    else if (inst == "pstore")
      emit("pstore [r1], r2");
    else
      emit(inst + " r1");
    if (result)
      save(&i);
    return true;
  }
  static bool isContextSwitch(const Function *f) {
    return f && f->isDeclaration() && f->getName() == "symphony_switch_context";
  }
  void switchContext() {
    S resume = fresh("context_resume");
    emit("push r13");
    codeAddress("r12", resume);
    emit("push r12");
    emit("store_32 [r1], sp");
    emit("mov sp, r2");
    emit("mov r1, r3");
    emit("pop r12");
    emit("pop r13");
    emit("jmp r12");
    label(resume);
  }
  void call(const CallBase &i) {
    if (const auto *assembly = dyn_cast<InlineAsm>(i.getCalledOperand());
        assembly && isa<CallInst>(i) && assembly->getAsmString().empty()) {
      // Empty asm constrains the optimizer. Tied outputs preserve the value
      // of their input, and an indirect output still updates its destination.
      StringRef constraints = assembly->getConstraintString();
      if (i.getType()->isVoidTy() && assembly->hasSideEffects() &&
          ((i.arg_empty() && constraints == "~{memory}") ||
           (i.arg_size() == 1 && constraints == "r,~{memory}")))
        return;
      if ((constraints == "=r,0" || constraints == "=r,0,~{memory}") &&
          i.arg_size() == 1 &&
          i.getType() == i.getArgOperand(0)->getType()) {
        if (wideScalar(i.getType())) {
          loadWide(i.getArgOperand(0), "r1", "r2");
          saveWide(i);
        } else {
          load(i.getArgOperand(0), "r1");
          save(&i);
        }
        return;
      }
      if (constraints == "=*rm,0" && i.getType()->isVoidTy() &&
          i.arg_size() == 2 && i.getArgOperand(0)->getType()->isPointerTy() &&
          i.getParamElementType(0) == i.getArgOperand(1)->getType()) {
        Value *value = i.getArgOperand(1);
        load(i.getArgOperand(0), "r3");
        if (wideScalar(value->getType())) {
          loadWide(value, "r1", "r2");
          emit("store_32 [r3], r1");
          emit("add r3, r3, 4");
          emit("store_32 [r3], r2");
        } else {
          load(value, "r1");
          emit("store_" + std::to_string(memoryWidth(value->getType())) + " [r3], r1");
        }
        return;
      }
    }
    if (i.isInlineAsm())
      fail("inline assembly is unsupported: " + str(&i));
    if (auto *ci = dyn_cast<CallInst>(&i); ci && ci->isMustTailCall())
      fail("musttail calls are unsupported");
    auto *f = dyn_cast<Function>(i.getCalledOperand()->stripPointerCastsAndAliases());
    if (f && f->isIntrinsic()) {
      if (intrinsic(i, *f))
        return;
      fail("unsupported LLVM intrinsic: " + f->getName().str());
    }
    bool contextSwitch = isContextSwitch(f);
    if (contextSwitch &&
        (i.arg_size() != 3 || !i.getType()->isIntegerTy(32) ||
         !i.getArgOperand(0)->getType()->isPointerTy() ||
         !i.getArgOperand(1)->getType()->isIntegerTy(32) ||
         !i.getArgOperand(2)->getType()->isIntegerTy(32)))
      fail("invalid symphony_switch_context signature");
    if (f && f->isDeclaration() && !contextSwitch) {
      if (device(i, f->getName()))
        return;
      fail("unresolved function: " + f->getName().str());
    }
    for (unsigned a = 0; a < i.arg_size(); ++a)
      if (i.isByValArgument(a) || i.paramHasAttr(a, Attribute::InAlloca))
        fail("aggregate call ABI is unsupported");
    auto saved = callSavedRegisters.find(&i);
    if (saved != callSavedRegisters.end())
      for (const auto &reg : saved->second)
        saveAt(callSaveSlots.at(reg), reg);
    SmallVector<Type *, 8> argTypes;
    for (const auto &arg : i.args())
      argTypes.push_back(arg->getType());
    auto layout = arguments(argTypes, i.getFunctionType()->getNumParams());
    unsigned extra = layout.words > 6 ? layout.words - 6 : 0;
    unsigned padding = extra % 2 ? 4 : 0;
    if (padding)
      emit("sub sp, sp, 4");
    unsigned cursor = layout.words;
    for (unsigned a = i.arg_size(); a > 0 && layout.firstWord[a - 1] >= 6; --a) {
      unsigned first = layout.firstWord[a - 1];
      auto *value = i.getArgOperand(a - 1);
      bool wide = wideScalar(value->getType());
      unsigned array = arrayWords(value->getType());
      unsigned words = array ? array : (wide ? 2 : 1);
      for (; cursor > first + words; --cursor)
        emit("push zr");
      if (array) {
        for (unsigned word = array; word > 0; --word) {
          loadArrayWord(value, word - 1, "r1");
          emit("push r1");
        }
        cursor = first;
        continue;
      }
      if (wide) {
        loadWide(value, "r1", "r2");
        emit("push r2");
      } else {
        load(value, "r1");
      }
      emit("push r1");
      cursor = first;
    }
    for (; cursor > 6; --cursor)
      emit("push zr");
    for (unsigned a = 0; a < i.arg_size() && layout.firstWord[a] < 6; ++a) {
      unsigned first = layout.firstWord[a];
      auto *value = i.getArgOperand(a);
      S high = "r" + std::to_string(first + 1);
      if (wideScalar(value->getType()))
        loadWide(value, high, "r" + std::to_string(first + 2));
      else
        load(value, high);
    }
    if (contextSwitch)
      switchContext();
    else if (f)
      emit("call " + functions.at(f));
    else {
      load(i.getCalledOperand(), "r11");
      S back = fresh("indirect_return");
      codeAddress("r12", back);
      emit("push r12");
      emit("jmp r11");
      label(back);
    }
    if (extra)
      emit("add sp, sp, " + std::to_string(extra * 4 + padding));
    if (saved != callSavedRegisters.end())
      for (const auto &reg : saved->second) {
        frameAddress("r12", -int(callSaveSlots.at(reg)));
        emit("load_32 " + reg + ", [r12]");
      }
    if (wideScalar(i.getType()))
      saveWide(i);
    else if (!i.getType()->isVoidTy())
      save(&i);
  }
  void loadWide(const Value *value, const S &hi, const S &lo) {
    if (auto *constant = dyn_cast<ConstantInt>(value)) {
      uint64_t bits = constant->getZExtValue();
      imm(hi, bits >> 32);
      imm(lo, bits);
      return;
    }
    if (auto *fp = dyn_cast<ConstantFP>(value)) {
      uint64_t bits = fp->getValueAPF().bitcastToAPInt().getZExtValue();
      imm(hi, bits >> 32);
      imm(lo, bits);
      return;
    }
    if (isa<UndefValue>(value)) {
      imm(hi, 0);
      imm(lo, 0);
      return;
    }
    auto slot = slots.find(value);
    if (slot == slots.end())
      fail("no 64-bit value slot: " + str(value));
    loadWideAt(slot->second, hi, lo);
  }
  void loadWideAt(unsigned slot, const S &hi, const S &lo) {
    frameAddress("r12", -int(slot));
    emit("load_32 " + hi + ", [r12]");
    emit("add r12, r12, 4");
    emit("load_32 " + lo + ", [r12]");
  }
  void loadArrayWord(const Value *value, unsigned word, const S &reg) {
    if (auto *constant = dyn_cast<Constant>(value)) {
      unsigned wordsPerElement = value->getType()->getArrayElementType()
                                     ->getIntegerBitWidth() / 32;
      auto *element = constant->getAggregateElement(word / wordsPerElement);
      if (auto *integer = dyn_cast_or_null<ConstantInt>(element)) {
        unsigned shift = 32 * (wordsPerElement - 1 - word % wordsPerElement);
        imm(reg, uint32_t(integer->getZExtValue() >> shift));
      } else if (isa_and_nonnull<UndefValue>(element) || isa<UndefValue>(constant)) {
        imm(reg, 0);
      } else {
        fail("unsupported integer array constant: " + str(value));
      }
      return;
    }
    frameAddress("r12", -int(slots.at(value) - 4 * word));
    emit("load_32 " + reg + ", [r12]");
  }
  void saveWideAt(unsigned slot) {
    saveAt(slot, "r1");
    saveAt(slot - 4, "r2");
  }
  void saveWide(const Instruction &i) {
    if (!i.use_empty())
      saveWideAt(slots.at(&i));
  }
  void shiftWide(const BinaryOperator &i) {
    bool left = i.getOpcode() == Instruction::Shl;
    bool sign = i.getOpcode() == Instruction::AShr;
    S down = sign ? "asr " : "lsr ";
    auto shiftWholeWord = [&](const S &count) {
      if (left) {
        emit("lsl r1, r2, " + count);
        imm("r2", 0);
      } else {
        emit(down + "r2, r1, " + count);
        if (sign)
          emit("asr r1, r1, 31");
        else
          imm("r1", 0);
      }
    };
    auto shiftAcrossWords = [&](const S &count, const S &cross) {
      if (left) {
        emit("lsr r5, r2, " + cross);
        emit("lsl r1, r1, " + count);
        emit("or r1, r1, r5");
        emit("lsl r2, r2, " + count);
      } else {
        emit("lsl r5, r1, " + cross);
        emit("lsr r2, r2, " + count);
        emit("or r2, r2, r5");
        emit(down + "r1, r1, " + count);
      }
    };
    if (auto *amount = dyn_cast<ConstantInt>(i.getOperand(1))) {
      if (amount->getValue().uge(64))
        fail("constant i64 shift count must be below 64: " + str(&i));
      unsigned shift = amount->getZExtValue();
      if (shift >= 32)
        shiftWholeWord(std::to_string(shift - 32));
      else if (shift)
        shiftAcrossWords(std::to_string(shift), std::to_string(32 - shift));
      return;
    }

    // Counts outside 0..63 produce poison in LLVM. Mask them so the
    // generated code only issues machine shifts with counts below 32.
    loadWide(i.getOperand(1), "r3", "r4");
    emit("and r4, r4, 63");
    S whole = fresh("wide_shift_word"), done = fresh("wide_shift_done");
    emit("cmp r4, 0");
    emit("je " + done);
    emit("cmp r4, 32");
    emit("jae " + whole);
    imm("r6", 32);
    emit("sub r6, r6, r4");
    shiftAcrossWords("r4", "r6");
    emit("jmp " + done);
    label(whole);
    emit("sub r4, r4, 32");
    shiftWholeWord("r4");
    label(done);
  }
  void multiplyWide() {
    // Cross terms contribute only to the high word of the result.
    emit("mul r1, r1, r4");
    emit("mul r3, r3, r2");
    emit("add r1, r1, r3");
    emit("mul r12, r2, r4");

    // Recover the high word of the low-word product from 16-bit limbs.
    emit("lsr r3, r2, 16");
    emit("lsr r5, r4, 16");
    emit("and r2, r2, 65535");
    emit("and r4, r4, 65535");
    emit("mul r6, r2, r4");
    emit("mul r4, r3, r4");
    emit("mul r2, r2, r5");
    emit("mul r3, r3, r5");
    emit("add r1, r1, r3");

    emit("lsr r3, r4, 16");
    emit("add r1, r1, r3");
    emit("lsr r3, r2, 16");
    emit("add r1, r1, r3");
    emit("and r4, r4, 65535");
    emit("and r2, r2, 65535");
    emit("lsr r6, r6, 16");
    emit("add r6, r6, r2");
    emit("add r6, r6, r4");
    emit("lsr r6, r6, 16");
    emit("add r1, r1, r6");
    emit("mov r2, r12");
  }
  void negateWide(const S &hi, const S &lo) {
    S done = fresh("wide_negated");
    emit("not " + hi + ", " + hi);
    emit("sub " + lo + ", zr, " + lo);
    emit("cmp " + lo + ", 0");
    emit("jne " + done);
    emit("add " + hi + ", " + hi + ", 1");
    label(done);
  }
  void divideWide(unsigned opcode) {
    bool remainder = opcode == Instruction::URem || opcode == Instruction::SRem;
    bool signedOperation = opcode == Instruction::SDiv || opcode == Instruction::SRem;
    S divide = fresh("wide_divide"), loop = fresh("wide_divide_loop"),
      subtract = fresh("wide_divide_subtract"), skip = fresh("wide_divide_skip"),
      noBorrow = fresh("wide_divide_no_borrow"), finish = fresh("wide_divide_finish");

    emit("push r7");
    if (signedOperation) {
      S numeratorReady = fresh("wide_divide_numerator"), divisorReady = fresh("wide_divide_divisor");
      emit("push r8");
      emit(remainder ? "mov r8, r1" : "xor r8, r1, r3");
      emit("cmp r1, 0");
      emit("jge " + numeratorReady);
      negateWide("r1", "r2");
      label(numeratorReady);
      emit("cmp r3, 0");
      emit("jge " + divisorReady);
      negateWide("r3", "r4");
      label(divisorReady);
    }
    emit("or r7, r1, r3");
    emit("cmp r7, 0");
    emit("jne " + divide);
    emit(remainder ? "mod r2, r2, r4" : "div r2, r2, r4");
    emit("jmp " + finish);

    // Shift one numerator bit into the remainder, and shift the quotient bit
    // into the vacated position. The remainder never exceeds the input prefix.
    label(divide);
    imm("r5", 0);
    imm("r6", 0);
    imm("r12", 64);
    label(loop);
    emit("lsr r7, r6, 31");
    emit("lsl r5, r5, 1");
    emit("or r5, r5, r7");
    emit("lsl r6, r6, 1");
    emit("lsr r7, r1, 31");
    emit("or r6, r6, r7");
    emit("lsr r7, r2, 31");
    emit("lsl r1, r1, 1");
    emit("or r1, r1, r7");
    emit("lsl r2, r2, 1");
    emit("cmp r5, r3");
    emit("jb " + skip);
    emit("ja " + subtract);
    emit("cmp r6, r4");
    emit("jb " + skip);
    label(subtract);
    emit("cmp r6, r4");
    emit("jae " + noBorrow);
    emit("sub r5, r5, 1");
    label(noBorrow);
    emit("sub r5, r5, r3");
    emit("sub r6, r6, r4");
    emit("or r2, r2, 1");
    label(skip);
    emit("sub r12, r12, 1");
    emit("cmp r12, 0");
    emit("jne " + loop);
    if (remainder) {
      emit("mov r1, r5");
      emit("mov r2, r6");
    }
    label(finish);
    if (signedOperation) {
      S done = fresh("wide_divide_signed_done");
      emit("cmp r8, 0");
      emit("jge " + done);
      negateWide("r1", "r2");
      label(done);
      emit("pop r8");
    }
    emit("pop r7");
  }
  void wideResult(const Instruction &i) {
    if (auto *l = dyn_cast<LoadInst>(&i)) {
      if (l->isAtomic())
        fail("atomic i64 load is unsupported");
      load(l->getPointerOperand(), "r3");
      emit("load_32 r1, [r3]");
      emit("add r3, r3, 4");
      emit("load_32 r2, [r3]");
    } else if (isa<BitCastInst>(i) && wideScalar(i.getOperand(0)->getType())) {
      loadWide(i.getOperand(0), "r1", "r2");
    } else if (auto *freeze = dyn_cast<FreezeInst>(&i)) {
      loadWide(freeze->getOperand(0), "r1", "r2");
    } else if (isa<ZExtInst, SExtInst>(i) &&
               scalar(i.getOperand(0)->getType())) {
      load(i.getOperand(0), "r2");
      if (isa<SExtInst>(i)) {
        sign("r2", width(i.getOperand(0)->getType()));
        emit("asr r1, r2, 31");
      } else {
        imm("r1", 0);
      }
    } else if (auto *s = dyn_cast<SelectInst>(&i)) {
      S yes = fresh("wide_select_yes"), done = fresh("wide_select_done");
      load(s->getCondition(), "r1");
      emit("cmp r1, 0");
      emit("jne " + yes);
      loadWide(s->getFalseValue(), "r1", "r2");
      emit("jmp " + done);
      label(yes);
      loadWide(s->getTrueValue(), "r1", "r2");
      label(done);
    } else if (auto *b = dyn_cast<BinaryOperator>(&i)) {
      loadWide(b->getOperand(0), "r1", "r2");
      if (b->isShift()) {
        shiftWide(*b);
        saveWide(i);
        return;
      }
      loadWide(b->getOperand(1), "r3", "r4");
      switch (b->getOpcode()) {
      case Instruction::Add: {
        S done = fresh("wide_no_carry");
        emit("add r1, r1, r3");
        emit("add r2, r2, r4");
        emit("cmp r2, r4");
        emit("jae " + done);
        emit("add r1, r1, 1");
        label(done);
        break;
      }
      case Instruction::Sub: {
        S done = fresh("wide_no_borrow");
        emit("cmp r2, r4");
        emit("jae " + done);
        emit("sub r1, r1, 1");
        label(done);
        emit("sub r1, r1, r3");
        emit("sub r2, r2, r4");
        break;
      }
      case Instruction::And:
      case Instruction::Or:
      case Instruction::Xor: {
        S op = b->getOpcodeName();
        emit(op + " r1, r1, r3");
        emit(op + " r2, r2, r4");
        break;
      }
      case Instruction::Mul:
        multiplyWide();
        break;
      case Instruction::UDiv:
      case Instruction::URem:
      case Instruction::SDiv:
      case Instruction::SRem:
        divideWide(b->getOpcode());
        break;
      default:
        fail("unsupported i64 instruction: " + str(&i));
      }
    } else {
      fail("unsupported i64 instruction: " + str(&i));
    }
    saveWide(i);
  }
  void instruction(const Instruction &i) try {
    if (isa<PHINode>(i))
      return;
    if (auto *extract = dyn_cast<ExtractValueInst>(&i);
        extract && arrayWords(extract->getAggregateOperand()->getType())) {
      auto *array = extract->getAggregateOperand();
      unsigned index = extract->getIndices().front();
      if (extract->getType()->isIntegerTy(64)) {
        loadArrayWord(array, index * 2, "r1");
        loadArrayWord(array, index * 2 + 1, "r2");
        saveWide(*extract);
      } else {
        loadArrayWord(array, index, "r1");
        save(extract);
      }
      return;
    }
    if (auto *insert = dyn_cast<InsertValueInst>(&i);
        insert && arrayWords(insert->getType())) {
      unsigned first = insert->getIndices().front();
      unsigned slot = slots.at(insert);
      const Value *value = insert->getInsertedValueOperand();
      bool wide = wideScalar(value->getType());
      unsigned insertedWords = wide ? 2 : 1;
      first *= insertedWords;
      for (unsigned word = 0; word < arrayWords(insert->getType()); ++word) {
        if (word == first) {
          if (wide) {
            loadWide(value, "r1", "r2");
            saveAt(slot - 4 * (word + 1), "r2");
            saveAt(slot - 4 * word, "r1");
            ++word;
          } else {
            load(value, "r1");
            saveAt(slot - 4 * word, "r1");
          }
        } else {
          loadArrayWord(insert->getAggregateOperand(), word, "r1");
          saveAt(slot - 4 * word, "r1");
        }
      }
      return;
    }
    if (wideScalar(i.getType())) {
      if (auto *c = dyn_cast<CallInst>(&i))
        call(*c);
      else
        wideResult(i);
      return;
    }
    if (auto *extract = dyn_cast<ExtractValueInst>(&i);
        extract && singleWordArray(extract->getAggregateOperand()->getType())) {
      load(extract->getAggregateOperand(), "r1");
      save(extract);
      return;
    }
    if (auto *insert = dyn_cast<InsertValueInst>(&i);
        insert && singleWordArray(insert->getType())) {
      load(insert->getInsertedValueOperand(), "r1");
      save(insert);
      return;
    }
    if (auto *a = dyn_cast<AllocaInst>(&i)) {
      uint64_t alignment = a->getAlign().value();
      auto object = objects.find(a);
      if (object == objects.end()) {
        load(a->getArraySize(), "r1");
        uint64_t bytes = DL.getTypeAllocSize(a->getAllocatedType()).getFixedValue();
        if (bytes != 1) {
          imm("r2", uint32_t(bytes));
          emit("mul r1, r1, r2");
        }
        emit("sub r1, sp, r1");
        imm("r2", uint32_t(-std::max<uint64_t>(alignment, 8)));
        emit("and r1, r1, r2");
        emit("mov sp, r1");
        save(a);
        return;
      }
      frameAddress("r1", -int(object->second));
      if (alignment > 8) {
        emit("add r1, r1, " + std::to_string(alignment - 1));
        imm("r2", uint32_t(-alignment));
        emit("and r1, r1, r2");
      }
      save(a);
      return;
    }
    if (auto *b = dyn_cast<BinaryOperator>(&i)) {
      binary(*b);
      return;
    }
    if (auto *c = dyn_cast<ICmpInst>(&i)) {
      compare(*c);
      return;
    }
    if (auto *g = dyn_cast<GetElementPtrInst>(&i)) {
      gep(*g);
      return;
    }
    if (auto *c = dyn_cast<CastInst>(&i)) {
      if (isa<TruncInst>(c) && c->getSrcTy()->isIntegerTy(64)) {
        loadWide(c->getOperand(0), "r2", "r1");
        save(c);
        return;
      }
      unsigned src = width(c->getSrcTy());
      width(c->getDestTy());
      if (c->getOpcode() != Instruction::Trunc &&
          c->getOpcode() != Instruction::ZExt &&
          c->getOpcode() != Instruction::SExt &&
          c->getOpcode() != Instruction::BitCast &&
          c->getOpcode() != Instruction::PtrToInt &&
          c->getOpcode() != Instruction::PtrToAddr &&
          c->getOpcode() != Instruction::IntToPtr)
        fail("unsupported cast: " + str(&i));
      load(c->getOperand(0), "r1");
      if (c->getOpcode() == Instruction::SExt)
        sign("r1", src);
      save(c);
      return;
    }
    if (auto *l = dyn_cast<LoadInst>(&i)) {
      if (l->isAtomic())
        fail("atomic load is unsupported");
      if (l->getType()->isIntegerTy(24)) {
        load(l->getPointerOperand(), "r2");
        emit("load_8 r1, [r2]");
        for (unsigned byte = 1; byte < 3; ++byte) {
          emit("add r2, r2, 1");
          emit("load_8 r3, [r2]");
          emit("lsl r1, r1, 8");
          emit("or r1, r1, r3");
        }
        save(l);
        return;
      }
      S address = operandRegister(l->getPointerOperand(), "r2");
      S result = valueRegisters.count(l) ? valueRegisters.at(l) : "r1";
      emit("load_" + std::to_string(memoryWidth(l->getType())) + " " + result +
           ", [" + address + "]");
      save(l, result);
      return;
    }
    if (auto *s = dyn_cast<StoreInst>(&i)) {
      if (s->isAtomic())
        fail("atomic store is unsupported");
      if (s->getValueOperand()->getType()->isIntegerTy(24)) {
        load(s->getValueOperand(), "r1");
        load(s->getPointerOperand(), "r2");
        for (unsigned shift : {16, 8}) {
          emit("lsr r3, r1, " + std::to_string(shift));
          emit("store_8 [r2], r3");
          emit("add r2, r2, 1");
        }
        emit("store_8 [r2], r1");
        return;
      }
      if (wideScalar(s->getValueOperand()->getType())) {
        loadWide(s->getValueOperand(), "r1", "r2");
        load(s->getPointerOperand(), "r3");
        emit("store_32 [r3], r1");
        emit("add r3, r3, 4");
        emit("store_32 [r3], r2");
        return;
      }
      S value = operandRegister(s->getValueOperand(), "r1");
      S address = operandRegister(s->getPointerOperand(), "r2");
      emit("store_" +
           std::to_string(memoryWidth(s->getValueOperand()->getType())) + " [" +
           address + "], " + value);
      return;
    }
    if (auto *c = dyn_cast<CallInst>(&i)) {
      call(*c);
      return;
    }
    if (auto *s = dyn_cast<SelectInst>(&i)) {
      S yes = fresh("select_yes"), done = fresh("select_done");
      load(s->getCondition(), "r1");
      emit("cmp r1, 0");
      emit("jne " + yes);
      load(s->getFalseValue(), "r1");
      emit("jmp " + done);
      label(yes);
      load(s->getTrueValue(), "r1");
      label(done);
      save(s);
      return;
    }
    if (auto *b = dyn_cast<UncondBrInst>(&i)) {
      edge(i.getParent(), b->getSuccessor(0));
      return;
    }
    if (auto *b = dyn_cast<CondBrInst>(&i)) {
      S yes = fresh("edge_true");
      auto *cmp = dyn_cast<ICmpInst>(b->getCondition());
      if (cmp && branchCompare(*cmp))
        emit(compareFlags(*cmp) + " " + yes);
      else {
        load(b->getCondition(), "r1");
        emit("cmp r1, 0");
        emit("jne " + yes);
      }
      edge(i.getParent(), b->getSuccessor(1));
      label(yes);
      edge(i.getParent(), b->getSuccessor(0));
      return;
    }
    if (auto *s = dyn_cast<SwitchInst>(&i)) {
      bool wide = s->getCondition()->getType()->isIntegerTy(64);
      if (wide)
        loadWide(s->getCondition(), "r1", "r2");
      else
        load(s->getCondition(), "r1");
      if (!wide && wideCode() && s->getNumCases() >= 16) {
        uint32_t first = UINT32_MAX, last = 0;
        for (auto &c : s->cases()) {
          uint32_t key = constant(c.getCaseValue());
          first = std::min(first, key);
          last = std::max(last, key);
        }
        uint64_t span = uint64_t(last) - first + 1;
        if (span <= 1024 && span <= 2 * s->getNumCases()) {
          S table = fresh("switch_table");
          std::map<const BasicBlock *, S> edges;
          std::vector<const BasicBlock *> destinations;
          for (const auto *successor : successors(i.getParent()))
            if (!edges.count(successor)) {
              edges.emplace(successor, fresh("switch_edge"));
              destinations.push_back(successor);
            }
          S fallback = edges.at(s->getDefaultDest());
          std::vector<S> targets(size_t(span), fallback);
          for (auto &c : s->cases())
            targets[constant(c.getCaseValue()) - first] = edges.at(c.getCaseSuccessor());
          if (first) {
            imm("r2", first);
            emit("sub r1, r1, r2");
          }
          emit("cmp r1, " + std::to_string(span));
          emit("jae " + fallback);
          codeAddress("r2", table);
          emit("lsl r1, r1, 2");
          emit("add r2, r2, r1");
          emit("load_32 r2, [r2]");
          if (FlatUser)
            emit("add r2, r2, r10");
          emit("jmp r2");
          label(table);
          for (const auto &target : targets)
            codeAddressWord(target);
          for (const auto *successor : destinations) {
            label(edges.at(successor));
            edge(i.getParent(), successor);
          }
          return;
        }
      }
      std::vector<std::pair<S, const BasicBlock *>> edges;
      for (auto &c : s->cases()) {
        S next = fresh("switch");
        if (wide) {
          S mismatch = fresh("switch_high_mismatch");
          loadWide(c.getCaseValue(), "r3", "r4");
          emit("cmp r1, r3");
          emit("jne " + mismatch);
          emit("cmp r2, r4");
          emit("je " + next);
          label(mismatch);
        } else {
          load(c.getCaseValue(), "r2");
          emit("cmp r1, r2");
          emit("je " + next);
        }
        edges.emplace_back(next, c.getCaseSuccessor());
      }
      edge(i.getParent(), s->getDefaultDest());
      for (auto &e : edges) {
        label(e.first);
        edge(i.getParent(), e.second);
      }
      return;
    }
    if (auto *r = dyn_cast<ReturnInst>(&i)) {
      if (auto *value = r->getReturnValue()) {
        if (wideScalar(value->getType()))
          loadWide(value, "r1", "r2");
        else
          load(value, "r1");
      } else
        imm("r1", 0);
      if (framePointer) {
        emit("mov sp, r13");
        emit("pop r13");
      }
      emit("ret");
      return;
    }
    if (auto *f = dyn_cast<FreezeInst>(&i)) {
      load(f->getOperand(0), "r1");
      save(f);
      return;
    }
    if (isa<UnreachableInst>(i)) {
      emit("jmp __sym_trap");
      return;
    }
    fail("unsupported instruction: " + str(&i));
  } catch (const std::runtime_error &e) {
    fail(S(e.what()) + "\n  IR: " + str(&i));
  }
  static bool machineCall(const Instruction &i) {
    auto *call = dyn_cast<CallBase>(&i);
    if (!call)
      return false;
    auto *callee =
        dyn_cast<Function>(call->getCalledOperand()->stripPointerCastsAndAliases());
    // Switching stacks has the same caller-register clobbers as a call.
    return !callee || !callee->isDeclaration() || isContextSwitch(callee);
  }
  void assignRegisters(const Function &f) {
    valueRegisters.clear();
    callSavedRegisters.clear();
    std::vector<const Value *> values;
    std::map<const Value *, unsigned> ids;
    auto add = [&](const Value *v) {
      if (!v->use_empty() && (scalar(v->getType()) || singleWordArray(v->getType()))) {
        ids[v] = unsigned(values.size());
        values.push_back(v);
      }
    };
    // Keep allocation local in very large functions. A CFG-wide interference
    // graph can grow quadratically when many paths merge in a dispatch loop.
    const bool localOnly = f.getInstructionCount() > 2048;
    if (!localOnly)
      for (const auto &arg : f.args())
        add(&arg);
    for (const auto &b : f)
      for (const auto &i : b) {
        if (auto *cmp = dyn_cast<ICmpInst>(&i); cmp && branchCompare(*cmp))
          continue;
        if (localOnly &&
            (isa<PHINode>(i) || llvm::any_of(i.users(), [&](const User *user) {
              auto *use = dyn_cast<Instruction>(user);
              return !use || use->getParent() != &b || isa<PHINode>(use);
            })))
          continue;
        if (!i.getType()->isVoidTy())
          add(&i);
      }
    using Live = std::set<unsigned>;
    std::map<const BasicBlock *, Live> uses, defs, liveIn, liveOut;
    std::vector<uint64_t> cost(values.size(), 1);
    std::vector<uint64_t> callCost(values.size(), 0);
    std::map<const BasicBlock *, uint64_t> blockWeight;
    std::map<const CallBase *, Live> acrossCalls;
    // Loop nesting weights spill choices toward keeping hot loop values.
    DominatorTree dom(const_cast<Function &>(f));
    LoopInfo loops(dom);
    for (const auto &b : f) {
      uint64_t weight = 1;
      for (unsigned n = 0; n < std::min(loops.getLoopDepth(&b), 3u); ++n)
        weight *= 10;
      blockWeight[&b] = weight;
      for (const auto &i : b) {
        if (!isa<PHINode>(i))
          for (const auto &operand : i.operands()) {
            auto id = ids.find(operand.get());
            if (id == ids.end())
              continue;
            if (!defs[&b].count(id->second))
              uses[&b].insert(id->second);
            cost[id->second] += weight;
          }
        auto id = ids.find(&i);
        if (id != ids.end()) {
          defs[&b].insert(id->second);
          cost[id->second] += weight;
        }
      }
    }
    // PHI operands are used on incoming edges. PHI definitions are already
    // excluded from liveIn by defs, so the remaining successor uses are shared
    // by all incoming edges.
    std::map<const BasicBlock *, Live> phiUses;
    for (const auto &b : f)
      for (const auto &phi : b.phis())
        if (!phi.use_empty())
          for (unsigned i = 0; i < phi.getNumIncomingValues(); ++i) {
            auto incoming = ids.find(phi.getIncomingValue(i));
            if (incoming != ids.end())
              phiUses[phi.getIncomingBlock(i)].insert(incoming->second);
          }
    std::vector<const BasicBlock *> pending;
    std::set<const BasicBlock *> queued;
    for (const auto &b : f) {
      pending.push_back(&b);
      queued.insert(&b);
    }
    while (!pending.empty()) {
      const BasicBlock *b = pending.back();
      pending.pop_back();
      queued.erase(b);
      Live out = phiUses[b];
      for (const auto *succ : successors(b)) {
        const auto &in = liveIn[succ];
        out.insert(in.begin(), in.end());
      }
      Live in = uses[b];
      for (unsigned v : out)
        if (!defs[b].count(v))
          in.insert(v);
      liveOut[b] = std::move(out);
      if (in != liveIn[b]) {
        liveIn[b] = std::move(in);
        for (const auto *pred : predecessors(b))
          if (queued.insert(pred).second)
            pending.push_back(pred);
      }
    }
    std::vector<Live> graph(values.size());
    Live mustSpill;
    auto interfere = [&](unsigned a, unsigned b) {
      if (a != b) {
        graph[a].insert(b);
        graph[b].insert(a);
      }
    };
    for (const auto &b : f) {
      Live live = liveOut[&b];
      for (auto it = b.rbegin(); it != b.rend(); ++it) {
        const Instruction &i = *it;
        auto dest = ids.find(&i);
        if (dest != ids.end()) {
          for (unsigned v : live)
            interfere(dest->second, v);
          live.erase(dest->second);
        }
        // Keep profitable values in registers between calls; spill only at
        // actual call sites. ABI and inline device/intrinsic behavior stay
        // intact.
        if (machineCall(i)) {
          acrossCalls[cast<CallBase>(&i)] = live;
          for (unsigned v : live)
            callCost[v] += blockWeight[&b];
        }
        if (!isa<PHINode>(i))
          for (const auto &operand : i.operands()) {
            auto id = ids.find(operand.get());
            if (id != ids.end())
              live.insert(id->second);
          }
      }
      if (&b == &f.getEntryBlock())
        for (const auto &arg : f.args()) {
          auto id = ids.find(&arg);
          if (id != ids.end())
            for (unsigned v : live)
              interfere(id->second, v);
        }
    }
    // Call-site save/reload costs four instructions per register. Values with
    // too few other accesses are cheaper to leave in a stack home throughout.
    for (unsigned v = 0; v < values.size(); ++v)
      if (callCost[v] && cost[v] <= 3 * callCost[v])
        mustSpill.insert(v);
    // Optimistic graph coloring: simplify low-degree nodes first; when under
    // pressure, prefer spilling values with low loop-weighted use cost.
    const unsigned registerCount = linuxUser() ? 2 : wideCode() ? 4 : 5;
    Live remaining;
    for (unsigned n = 0; n < values.size(); ++n)
      if (!mustSpill.count(n))
        remaining.insert(n);
    std::vector<unsigned> degrees(values.size());
    Live lowDegree;
    for (unsigned v : remaining) {
      for (unsigned other : graph[v])
        degrees[v] += remaining.count(other);
      if (degrees[v] < registerCount)
        lowDegree.insert(v);
    }
    std::vector<unsigned> order;
    while (!remaining.empty()) {
      unsigned chosen = *remaining.begin();
      if (!lowDegree.empty()) {
        chosen = *lowDegree.begin();
        lowDegree.erase(lowDegree.begin());
      } else {
        for (unsigned v : remaining)
          if (cost[v] * degrees[chosen] < cost[chosen] * degrees[v])
            chosen = v;
      }
      order.push_back(chosen);
      remaining.erase(chosen);
      for (unsigned other : graph[chosen])
        if (remaining.count(other) && --degrees[other] == registerCount - 1)
          lowDegree.insert(other);
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
      unsigned v = *it;
      std::set<S> occupied;
      for (unsigned other : graph[v]) {
        auto reg = valueRegisters.find(values[other]);
        if (reg != valueRegisters.end())
          occupied.insert(reg->second);
      }
      // Prefer the same register as related PHIs where interference permits.
      S preferred;
      for (auto *user : values[v]->users())
        if (isa<PHINode>(user)) {
          auto reg = valueRegisters.find(user);
          if (reg != valueRegisters.end() && !occupied.count(reg->second))
            preferred = reg->second;
        }
      if (auto *phi = dyn_cast<PHINode>(values[v]))
        for (const auto &incoming : phi->incoming_values()) {
          auto reg = valueRegisters.find(incoming.get());
          if (reg != valueRegisters.end() && !occupied.count(reg->second))
            preferred = reg->second;
        }
      if (!preferred.empty())
        valueRegisters[values[v]] = preferred;
      else
        for (unsigned n = 7; n < 7 + registerCount; ++n) {
          S reg = "r" + std::to_string(n);
          if (!occupied.count(reg)) {
            valueRegisters[values[v]] = reg;
            break;
          }
        }
    }
    for (const auto &[call, live] : acrossCalls)
      for (unsigned v : live) {
        auto reg = valueRegisters.find(values[v]);
        if (reg != valueRegisters.end())
          callSavedRegisters[call].push_back(reg->second);
      }
  }
  void function(const Function &f) try {
    if (!f.getReturnType()->isVoidTy() && !wideScalar(f.getReturnType()))
      width(f.getReturnType());
    auto layout = arguments(f.getFunctionType()->params(), f.arg_size());
    varargsOffset = f.isVarArg() ? 8 + (std::max(6u, layout.words) - 6) * 4 : 0;
    slots.clear();
    assignRegisters(f);
    objects.clear();
    phiTemps.clear();
    callSaveSlots.clear();
    frame = 0;
    bool dynamicStack = false;
    for (auto &a : f.args()) {
      if (a.hasByValAttr() || a.hasInAllocaAttr())
        fail("aggregate parameter ABI is unsupported");
      if (!a.use_empty() && !valueRegisters.count(&a)) {
        unsigned array = arrayWords(a.getType());
        if (array)
          slots[&a] = allocate(4 * array, DL.getABITypeAlign(a.getType()).value());
        else
          slots[&a] = wideScalar(a.getType()) ? allocate(8, 8) : allocate(4);
      }
    }
    for (auto &b : f)
      for (auto &i : b) {
        if (!i.getType()->isVoidTy()) {
          if (unsigned array = arrayWords(i.getType())) {
            if (!isa<InsertValueInst>(i))
              fail("unsupported integer array instruction: " + str(&i));
            slots[&i] = allocate(4 * array, DL.getABITypeAlign(i.getType()).value());
            continue;
          }
          if (wideScalar(i.getType())) {
            if (!i.use_empty())
              slots[&i] = allocate(8, 8);
            continue;
          }
          if (!scalar(i.getType()) && !singleWordArray(i.getType()))
            fail("unsupported instruction result: " + str(&i));
          width(i.getType());
          auto *cmp = dyn_cast<ICmpInst>(&i);
          if (!i.use_empty() && !valueRegisters.count(&i) &&
              !(cmp && branchCompare(*cmp)))
            slots[&i] = allocate(4);
        }
        if (auto *a = dyn_cast<AllocaInst>(&i)) {
          storageType(a->getAllocatedType());
          auto *n = dyn_cast<ConstantInt>(a->getArraySize());
          if (!n || a->getParent() != &f.getEntryBlock()) {
            if (!scalar(a->getArraySize()->getType()) ||
                a->getAlign().value() > UINT32_MAX ||
                DL.getTypeAllocSize(a->getAllocatedType()).getFixedValue() > UINT32_MAX)
              fail("dynamic alloca exceeds 32-bit stack limits");
            dynamicStack = true;
            continue;
          }
          uint64_t count = n->getLimitedValue(65521),
                   size = DL.getTypeAllocSize(a->getAllocatedType())
                              .getFixedValue();
          if (size > 65520 || count > 65520 || (count && size > 65520 / count))
            fail("alloca exceeds frame limit");
          uint64_t alignment = a->getAlign().value();
          if (alignment > 65520)
            fail("alloca exceeds frame limit");
          // The incoming frame is at least 8-byte aligned. Reserve space
          // for rounding this object's address upward inside its slot.
          uint64_t padding = alignment > 8 ? alignment - 8 : 0;
          objects[a] = allocate(std::max(uint64_t(1), size * count) + padding,
                                std::min<uint64_t>(alignment, 8));
        }
      }
    std::set<S> savedRegs;
    for (const auto &[call, regs] : callSavedRegisters)
      savedRegs.insert(regs.begin(), regs.end());
    for (const auto &reg : savedRegs)
      callSaveSlots[reg] = allocate(4);
    for (const auto &b : f)
      for (const auto *succ : successors(&b))
        for (auto *p : orderCopies(&b, succ).second)
          if (!phiTemps.count(p))
            phiTemps[p] = wideScalar(p->getType()) ? allocate(8, 8) : allocate(4);
    frame = unsigned(aligned(frame, 8));
    framePointer = frame != 0 || f.isVarArg() || dynamicStack;
    for (const auto &b : f)
      for (const auto &i : b)
        if (machineCall(i))
          framePointer = true;
    for (const auto &arg : f.args())
      if (layout.firstWord[arg.getArgNo()] >= 6 && !arg.use_empty())
        framePointer = true;
    O << "\n; function " << f.getName().str() << ", frame " << frame
      << " bytes\n";
    label(functions.at(&f));
    if (framePointer) {
      emit("push r13");
      emit("mov r13, sp");
    }
    if (frame > 65535) {
      imm("r12", frame);
      emit("sub sp, sp, r12");
    } else if (frame)
      emit("sub sp, sp, " + std::to_string(frame));
    for (auto &a : f.args()) {
      if (a.use_empty())
        continue;
      unsigned index = layout.firstWord[a.getArgNo()];
      if (unsigned words = arrayWords(a.getType())) {
        unsigned slot = slots.at(&a);
        for (unsigned word = 0; word < words; ++word) {
          frameAddress("r12", 8 + int(index - 6 + word) * 4);
          emit("load_32 r1, [r12]");
          saveAt(slot - 4 * word, "r1");
        }
        continue;
      }
      if (wideScalar(a.getType())) {
        unsigned slot = slots.at(&a);
        if (index < 6) {
          saveAt(slot, "r" + std::to_string(index + 1));
          saveAt(slot - 4, "r" + std::to_string(index + 2));
        } else {
          frameAddress("r12", 8 + int(index - 6) * 4);
          emit("load_32 r1, [r12]");
          emit("add r12, r12, 4");
          emit("load_32 r2, [r12]");
          saveAt(slot, "r1");
          saveAt(slot - 4, "r2");
        }
        continue;
      }
      if (index < 6)
        save(&a, "r" + std::to_string(index + 1));
      else {
        frameAddress("r12", 8 + int(index - 6) * 4);
        emit("load_32 r1, [r12]");
        save(&a);
      }
    }
    for (auto &b : f) {
      label(blocks.at(&b));
      for (auto &i : b)
        instruction(i);
    }
  } catch (const std::runtime_error &e) {
    fail("in " + f.getName().str() + ": " + e.what());
  }

public:
  explicit Backend(Module &m)
      : M(m), DL(m.getDataLayout()), codeSize(VAddrOffset + CodeBase),
        dataEnd(VAddrOffset + DataBase) {}
  S run(ArrayRef<SectionRule> rules, const std::set<StringRef> &mappedSections) {
    bool zeroStorage = ClearBSS || linuxUser();
    if (DL.isLittleEndian() || DL.getPointerSizeInBits() != 32)
      fail("input IR must have a big-endian, 32-bit-pointer DataLayout; use "
           "symphony-cc instead of host clang");
    if (DataBase < 4096 || DataBase > 0x1000000 || DataBase % 8)
      fail("data-base must be 8-byte aligned in [4096, 16777216]");
    if (CodeBase % 4 || CodeBase >= DataBase)
      fail("code-base must be 4-byte aligned and below data-base");
    if (FlatUser && (CodeBase || DataBase % 32 || ClearBSS ||
                     !InitialStack.empty() || UserReturnVector || !ExceptionHandler.empty()))
      fail("bFLT requires code-base zero, a 32-byte aligned data-base and the Linux entry stack");
    if (FlatUser && ElfUser)
      fail("flat-user and elf-user are mutually exclusive");
    if (ElfUser && (!VAddrOffset || CodeBase || ClearBSS ||
                    !InitialStack.empty() || UserReturnVector || !ExceptionHandler.empty()))
      fail("elf-user requires nonzero --vaddr-offset, code-base zero, and the Linux entry stack");
    if (FlatExternalTls && !linuxUser())
      fail("flat-external-tls requires flat-user or elf-user");
    if (UserReturnVector &&
        (UserReturnVector % 4 || UserReturnVector >= CodeBase ||
         UserReturnVector > 65535))
      fail("user-return-vector must be a 16-bit aligned address below code-base");
    if (StackTop > 0x2000000 || StackTop % 8 || StackTop <= DataBase)
      fail("invalid stack-top (must be 8-byte aligned, above data, at most 32 "
           "MiB)");
    if (!M.ifunc_empty())
      fail("global ifuncs are unsupported");
    auto *entrySymbol = M.getNamedValue(Entry);
    auto *entry = entrySymbol
        ? dyn_cast<Function>(entrySymbol->stripPointerCastsAndAliases())
        : nullptr;
    bool processArgs = linuxUser() && entry && entry->arg_size() == 3 &&
                       entry->getArg(0)->getType()->isIntegerTy(32) &&
                       entry->getArg(1)->getType()->isPointerTy() &&
                       entry->getArg(2)->getType()->isPointerTy();
    if (!entry || entry->isDeclaration() || (entry->arg_size() && !processArgs))
      fail("entry must be a defined function taking no parameters or bFLT argc, argv, envp");
    if (wideScalar(entry->getReturnType()))
      fail("entry result must fit in 32 bits");
    auto *exceptionHandler = ExceptionHandler.empty() ? nullptr : M.getFunction(ExceptionHandler);
    if (!ExceptionHandler.empty() &&
        (!exceptionHandler || exceptionHandler->isDeclaration() ||
         exceptionHandler->arg_size() != 2 || exceptionHandler->isVarArg() ||
         !exceptionHandler->getReturnType()->isVoidTy() ||
         !exceptionHandler->getArg(0)->getType()->isPointerTy() ||
         !exceptionHandler->getArg(1)->getType()->isIntegerTy(32)))
      fail("exception-handler must name a defined void function taking a frame pointer and cause");
    auto parseRange = [&](StringRef option) {
      if (option.empty())
        return SectionBounds{};
      auto [start, stop] = option.split(':');
      if (start.empty() || stop.empty() || stop.contains(':') || start == stop)
        fail("invalid segment bounds: " + option.str());
      return resolveBounds(M, start, stop);
    };
    auto textRange = [&](StringRef option) {
      auto bounds = parseRange(option);
      for (auto *symbol : {bounds.start, bounds.stop})
        if (symbol && !codeSymbols.emplace(symbol, fresh("text_boundary")).second)
          fail("conflicting text boundary: " + symbol->getName().str());
      return bounds;
    };
    auto normalText = textRange(TextBounds);
    auto initText = textRange(InitTextBounds);
    SmallVector<std::pair<StringRef, SectionBounds>, 4> textSections;
    std::set<StringRef> groupedText;
    for (StringRef option : TextSectionBounds) {
      auto [section, bounds] = option.split(':');
      if (section.empty() || section == ".init.text" ||
          bounds.empty() || !groupedText.insert(section).second)
        fail("invalid --text-section-bounds mapping: " + option.str());
      textSections.emplace_back(section, textRange(bounds));
    }
    auto initRegion = parseRange(InitBounds);
    bool reclaimInit = !InitBounds.empty();
    constexpr unsigned initPage = 4096;
    if (reclaimInit) {
      if (DataBase % initPage)
        fail("init-bounds requires a page-aligned data-base");
      if (initRegion.start &&
          !codeSymbols.emplace(initRegion.start, fresh("init_boundary")).second)
        fail("init-bounds conflicts with a text boundary");
    }
    bool separateInitText = reclaimInit || !InitTextBounds.empty();
    auto isInitSection = [](StringRef section) {
      return section.starts_with(".init.") || section.starts_with(".initcall") ||
             section == ".con_initcall.init";
    };
    bool splitData = !ReadOnlyBounds.empty() || !DataBounds.empty() || !BssBounds.empty();
    if (!BssBounds.empty() && !zeroStorage)
      fail("bss-bounds requires --clear-bss");
    auto readOnlyData = parseRange(ReadOnlyBounds);
    auto writableData = parseRange(DataBounds);
    auto bssData = parseRange(BssBounds);
    auto textLabel = [&](const GlobalVariable *symbol) {
      if (symbol)
        label(codeSymbols.at(symbol));
    };
    for (auto &f : M)
      if (!f.isDeclaration()) {
        functions[&f] = fresh("fn_" + f.getName().str());
        // Function names may contain punctuation not accepted by the game
        // assembler.
        auto &name = functions[&f];
        for (char &c : name)
          if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
            c = '_';
        for (auto &b : f)
          blocks[&b] = fresh("block");
      }
    auto globalAlignment = [&](const GlobalVariable &g) {
      return std::max(DL.getABITypeAlign(g.getValueType()).value(),
                      g.getAlign().valueOrOne().value());
    };
    if (linuxUser()) {
      uint64_t offset = 0;
      for (bool zero : {false, true}) {
        for (auto &g : M.globals()) {
          if (!g.isThreadLocal())
            continue;
          if (g.isDeclaration() || g.getAddressSpace())
            fail("external or nonzero-AS TLS variable: " + g.getName().str());
          if (g.getInitializer()->isNullValue() != zero)
            continue;
          storageType(g.getValueType());
          uint64_t alignment = globalAlignment(g);
          if (alignment > TlsAlignment)
            fail("TLS variable requires alignment above 64: " + g.getName().str());
          offset = aligned(offset, alignment);
          tlsOffsets.emplace(&g, uint32_t(offset));
          offset += std::max(uint64_t(1),
                             DL.getTypeAllocSize(g.getValueType()).getFixedValue());
          if (offset > 0x1000000)
            fail("static TLS exceeds the Symphony address space");
        }
        if (!zero)
          tlsDataSize = offset;
      }
      tlsSize = offset;
      if (tlsDataSize) {
        tlsTemplate = aligned(dataEnd, TlsAlignment);
        dataEnd = tlsTemplate + tlsDataSize;
        if (dataEnd > uint64_t(VAddrOffset) + StackTop)
          fail("TLS template overlaps stack");
      }
    }
    const GlobalVariable *imageEnd = nullptr;
    if (!ImageEnd.empty()) {
      if (auto *symbol = M.getNamedValue(ImageEnd)) {
        imageEnd = dyn_cast<GlobalVariable>(symbol);
        if (!imageEnd || !imageEnd->isDeclaration() || imageEnd->isThreadLocal() ||
            imageEnd->getAddressSpace())
          fail("image-end-symbol must name an external data symbol");
      }
    }
    auto allocateGlobal = [&](GlobalVariable &g) {
      if (&g == imageEnd || &g == initRegion.stop || codeSymbols.count(&g) ||
          tlsOffsets.count(&g))
        return;
      if (g.getName().starts_with("llvm."))
        fail("LLVM special global is unsupported: " + g.getName().str());
      if (g.hasExternalWeakLinkage() && g.isDeclaration() && !g.getAddressSpace() &&
          !g.isThreadLocal()) {
        addresses.emplace(&g, 0);
        return;
      }
      if (g.isDeclaration() || g.isThreadLocal() || g.getAddressSpace())
        fail("external/TLS/nonzero-AS global unsupported: " +
             g.getName().str());
      storageType(g.getValueType());
      uint64_t alignment = globalAlignment(g);
      if (FlatUser && alignment > 64)
        fail("bFLT global requires alignment above 64: " + g.getName().str());
      dataEnd = aligned(dataEnd, alignment);
      addresses[&g] = uint32_t(dataEnd);
      uint64_t size = std::max(uint64_t(1),
                               DL.getTypeAllocSize(g.getValueType()).getFixedValue());
      if (dataEnd + size > uint64_t(VAddrOffset) + StackTop ||
          dataEnd + size - VAddrOffset > 0x2000000)
        fail("global data too large or overlaps stack");
      dataEnd += size;
    };
    // Place each table together before ordinary globals and BSS.
    std::map<S, std::vector<GlobalVariable *>> sections;
    for (auto &g : M.globals())
      if (!tlsOffsets.count(&g) && g.hasInitializer() &&
                                (mappedSections.count(g.getSection()) ||
                                 automaticBounds(M, g.getSection()) ||
                                 (reclaimInit && isInitSection(g.getSection()))))
        sections[g.getSection().str()].push_back(&g);
    auto defineBoundary = [&](const GlobalVariable *symbol) {
      if (symbol) {
        if (codeSymbols.count(symbol))
          fail("text boundary conflicts with data section: " + symbol->getName().str());
        auto [location, inserted] = addresses.emplace(symbol, uint32_t(dataEnd));
        if (!inserted && location->second != dataEnd)
          fail("conflicting section boundary symbol: " + symbol->getName().str());
      }
    };
    auto placeSection = [&](ArrayRef<GlobalVariable *> entries, SectionBounds bounds) {
      uint64_t alignment = 1;
      for (const auto *entry : entries)
        alignment = std::max(alignment, globalAlignment(*entry));
      if (bounds.start)
        alignment = std::max(alignment, bounds.start->getAlign().valueOrOne().value());
      dataEnd = aligned(dataEnd, alignment);
      if (dataEnd > uint64_t(VAddrOffset) + StackTop)
        fail("section alignment overlaps stack");
      defineBoundary(bounds.start);
      uint64_t start = dataEnd;
      for (auto *entry : entries)
        allocateGlobal(*entry);
      defineBoundary(bounds.stop);
      return start;
    };
    auto placeRule = [&](const SectionRule &rule) {
      SmallVector<GlobalVariable *, 8> entries;
      for (StringRef name : rule.sections) {
        auto section = sections.find(name.str());
        if (section != sections.end()) {
          entries.append(section->second.begin(), section->second.end());
          sections.erase(section);
        }
      }
      placeSection(entries, resolveBounds(M, rule.start, rule.stop));
    };
    if (reclaimInit) {
      for (const auto &rule : rules) {
        bool init = llvm::any_of(rule.sections, isInitSection);
        if (init && !llvm::all_of(rule.sections, isInitSection))
          fail("cannot combine reclaimable and resident sections in one rule");
        if (init)
          placeRule(rule);
      }
      for (auto section = sections.begin(); section != sections.end();) {
        if (isInitSection(section->first)) {
          placeSection(section->second, automaticBounds(M, section->first));
          section = sections.erase(section);
        } else {
          ++section;
        }
      }
      dataEnd = aligned(dataEnd, initPage);
      if (dataEnd > uint64_t(VAddrOffset) + StackTop)
        fail("init region overlaps stack");
      defineBoundary(initRegion.stop);
    }
    for (const auto &rule : rules)
      if (!reclaimInit || !isInitSection(rule.sections.front()))
        placeRule(rule);
    for (const auto &[section, entries] : sections)
      placeSection(entries, automaticBounds(M, section));
    uint64_t bssStart = 0;
    if (splitData) {
      SmallVector<GlobalVariable *, 16> readOnly, writable, zero;
      std::set<const GlobalVariable *> bounds = {
          readOnlyData.start, readOnlyData.stop, writableData.start,
          writableData.stop, bssData.start, bssData.stop,
      };
      for (auto &g : M.globals()) {
        if (bounds.count(&g) || addresses.count(&g) || tlsOffsets.count(&g))
          continue;
        if (!g.hasInitializer()) {
          allocateGlobal(g); // Diagnose unresolved symbols.
          continue;
        }
        if (g.isConstant() && !g.getSection().starts_with(".data"))
          readOnly.push_back(&g);
        else if (zeroStorage && g.getInitializer()->isNullValue() &&
                 (g.getSection().empty() || g.getSection().starts_with(".bss")))
          zero.push_back(&g);
        else
          writable.push_back(&g);
      }
      placeSection(readOnly, readOnlyData);
      placeSection(writable, writableData);
      if (linuxUser())
        dataEnd = aligned(dataEnd, 4);
      bssStart = placeSection(zero, bssData);
    } else if (zeroStorage) {
      for (auto &g : M.globals())
        if (!addresses.count(&g) &&
            (!g.hasInitializer() || !g.getInitializer()->isNullValue()))
          allocateGlobal(g);
      if (linuxUser())
        dataEnd = aligned(dataEnd, 4);
      bssStart = dataEnd;
      for (auto &g : M.globals())
        if (!addresses.count(&g) && g.hasInitializer() &&
            g.getInitializer()->isNullValue())
          allocateGlobal(g);
    } else {
      for (auto &g : M.globals())
        if (!addresses.count(&g))
          allocateGlobal(g);
    }
    uint32_t startupSP = VAddrOffset + StackTop;
    if (!InitialStack.empty()) {
      auto *stack = M.getNamedGlobal(InitialStack);
      if (!stack || !stack->hasInitializer() || stack->isConstant() ||
          !stack->getInitializer()->isNullValue())
        fail("initial-stack must name a writable zero-initialized global");
      initialStackBytes = DL.getTypeAllocSize(stack->getValueType()).getFixedValue();
      startupSP = addresses.at(stack) + initialStackBytes;
      if (initialStackBytes < 8 || addresses.at(stack) % 8 || startupSP % 8)
        fail("initial-stack must be at least eight bytes and aligned at both ends");
    }
    if (imageEnd && (codeSymbols.count(imageEnd) ||
                     !addresses.emplace(imageEnd, dataEnd).second))
      fail("image-end-symbol conflicts with a section boundary");
    if (linuxUser())
      initialStackBytes = 8192;
    data.resize((zeroStorage ? bssStart : dataEnd) - (VAddrOffset + DataBase), 0);
    O << "; Symphony LLVM backend 0.1. Big endian, 32-bit values/pointers.\n";
    if (CodeBase)
      O << "@" << CodeBase << "\n";
    textLabel(normalText.start);
    label("__sym_start");
    if (linuxUser()) {
      if (FlatUser)
        emit("counter r10");
      if (tlsSize && !FlatExternalTls)
        startTls();
      if (processArgs) {
        emit("load_32 r1, [sp]");
        emit("add r2, sp, 4");
        emit("add r3, r1, 1");
        emit("lsl r3, r3, 2");
        emit("add r3, r2, r3");
      }
      emit("lsr sp, sp, 3");
      emit("lsl sp, sp, 3");
    } else {
      imm("sp", startupSP);
    }
    if (ClearBSS && bssStart != dataEnd) {
      imm("r1", bssStart);
      imm("r2", dataEnd);
      label("__sym_clear_bss");
      emit("store_8 [r1], zr");
      emit("add r1, r1, 1");
      emit("cmp r1, r2");
      emit("jb __sym_clear_bss");
    }
    emit("call " + functions.at(entry));
    if (linuxUser()) {
      emit("mov r2, r1");
      emit("mov r1, 94");
      emit("trap");
    }
    label("__sym_halt");
    emit("jmp __sym_halt");
    if (tlsSize && !FlatExternalTls) {
      label("__sym_tls_start_failed");
      imm("r1", 94);
      imm("r2", 127);
      emit("trap");
      emit("jmp __sym_halt");
    }
    label("__sym_trap");
    if (linuxUser())
      emit("jmp __sym_trap");
    else
      emitRaw("jmp __sym_trap");
    if (wideCode() && !linuxUser() && !VAddrOffset) {
      label("__sym_far_taken");
      emitRaw("jmp r11");
    }
    if (exceptionHandler) {
      if (!VAddrOffset && codeSize > 65535)
        fail("exception-handler jump must be reachable from the fixed vector");
      label("__sym_exception_handler");
      emit("jmp " + functions.at(exceptionHandler));
    }
    for (auto &f : M)
      if (!f.isDeclaration() && (!separateInitText || f.getSection() != ".init.text") &&
          !groupedText.count(f.getSection()))
        function(f);
    for (const auto &[section, bounds] : textSections) {
      textLabel(bounds.start);
      for (auto &f : M)
        if (!f.isDeclaration() && f.getSection() == section)
          function(f);
      textLabel(bounds.stop);
    }
    textLabel(normalText.stop);
    if (reclaimInit) {
      unsigned start = aligned(codeSize, initPage);
      if (start > VAddrOffset + DataBase)
        fail("init text overlaps data");
      if (start != codeSize) {
        codeSize = start;
        O << "@" << (codeSize - VAddrOffset) << "\n";
      }
      textLabel(initRegion.start);
    }
    textLabel(initText.start);
    if (separateInitText)
      for (auto &f : M)
        if (!f.isDeclaration() && f.getSection() == ".init.text")
          function(f);
    textLabel(initText.stop);
    for (auto &g : M.globals())
      if (auto tls = tlsOffsets.find(&g); tls != tlsOffsets.end()) {
        if (!g.getInitializer()->isNullValue())
          initialize(g.getInitializer(), g.getValueType(),
                     tlsTemplate - (VAddrOffset + DataBase) + tls->second);
      } else if (g.hasInitializer() && (!zeroStorage || addresses.at(&g) < bssStart))
        initialize(g.getInitializer(), g.getValueType(),
                   addresses.at(&g) - (VAddrOffset + DataBase));
    if (!data.empty()) {
      // The default image relies on zeroed RAM beyond its last initialized byte.
      // With explicit BSS clearing the image must cover all initialized data.
      size_t initialized = data.size();
      while (!zeroStorage && initialized && data[initialized - 1] == 0)
        --initialized;
      O << "\n; Global addresses (zero tail uses initially zeroed RAM).\n";
      for (auto &g : M.globals())
        if (!tlsOffsets.count(&g))
          O << "; " << g.getName().str() << " = " << constant(&g) << "\n";
      if (initialized) {
        O << "@" << DataBase << "\n";
        for (size_t i = 0; i < initialized;) {
          size_t end = i;
          while (end < initialized && data[end] == 0)
            ++end;
          if (end == initialized && end > i)
            --end; // Emit the final byte so the image includes the zero tail.
          if (end - i >= 4) {
            O << "@" << DataBase + end << "\n";
            i = end;
          } else {
            O << "U8 " << unsigned(data[i++]) << "\n";
          }
        }
      }
    }
    if (ClearBSS && bssStart != dataEnd)
      O << "; __sym_bss_start = " << bssStart
        << "\n; __sym_bss_end = " << dataEnd << "\n";
    if (FlatUser) {
      O << "; bflt-layout " << DataBase << ' ' << bssStart << ' ' << dataEnd << '\n';
      for (uint32_t offset : flatRelocations)
        O << "; bflt-reloc " << offset << '\n';
    }
    if (ElfUser) {
      O << "; elf-layout " << VAddrOffset << ' ' << bssStart << ' ' << dataEnd << '\n';
    }
    S assembly = O.str();
    if (addressFixups.empty())
      return assembly;
    S output;
    output.reserve(assembly.size());
    size_t last = 0;
    for (const auto &fixup : addressFixups) {
      uint32_t address = fixup.expression ? constant(fixup.expression) :
                                            codeAddresses.at(fixup.label);
      output.append(assembly, last, fixup.offset - last);
      output += std::to_string((address >> fixup.shift) & fixup.mask);
      last = fixup.offset + 1;
    }
    output.append(assembly, last);
    return output;
  }
};

// Lower binary64 arithmetic to compiler-rt before computing liveness.
static void lowerDouble(Function &f) {
  Module &module = *f.getParent();
  SmallVector<Instruction *, 16> work;
  for (auto &block : f)
    for (auto &i : block)
      if (i.getType()->isDoubleTy() || isa<FCmpInst, FPToSIInst, FPToUIInst>(i))
        work.push_back(&i);

  for (auto *i : work) {
    IRBuilder<> b(i);
    Type *dbl = b.getDoubleTy();
    auto libcall = [&](StringRef name, Type *result, ArrayRef<Value *> operands) {
      SmallVector<Type *, 2> types;
      for (auto *operand : operands)
        types.push_back(operand->getType());
      return b.CreateCall(module.getOrInsertFunction(
                              name, FunctionType::get(result, types, false)),
                          operands);
    };
    Value *replacement = nullptr;
    Value *x = i->getNumOperands() ? i->getOperand(0) : nullptr;
    switch (i->getOpcode()) {
    case Instruction::FAdd:
    case Instruction::FSub:
    case Instruction::FMul:
    case Instruction::FDiv:
      if (i->getType() == dbl) {
        StringRef name = i->getOpcode() == Instruction::FAdd ? "__adddf3" :
                         i->getOpcode() == Instruction::FSub ? "__subdf3" :
                         i->getOpcode() == Instruction::FMul ? "__muldf3" : "__divdf3";
        replacement = libcall(name, dbl, {x, i->getOperand(1)});
      }
      break;
    case Instruction::FNeg:
      if (i->getType() == dbl)
        replacement = b.CreateBitCast(
            b.CreateXor(b.CreateBitCast(x, b.getInt64Ty()), b.getInt64(1ULL << 63)), dbl);
      break;
    case Instruction::Call:
      if (auto *intrinsic = dyn_cast<IntrinsicInst>(i);
          intrinsic && intrinsic->getIntrinsicID() == Intrinsic::fabs && i->getType() == dbl)
        replacement = b.CreateBitCast(
            b.CreateAnd(b.CreateBitCast(x, b.getInt64Ty()), b.getInt64(INT64_MAX)), dbl);
      break;
    case Instruction::FPToSI:
    case Instruction::FPToUI:
      if (x->getType() == dbl && i->getType() == b.getInt32Ty())
        replacement = libcall(i->getOpcode() == Instruction::FPToSI ? "__fixdfsi" : "__fixunsdfsi",
                              i->getType(), {x});
      break;
    case Instruction::SIToFP:
    case Instruction::UIToFP:
      if (i->getType() == dbl && x->getType() == b.getInt32Ty())
        replacement = libcall(i->getOpcode() == Instruction::SIToFP ? "__floatsidf" : "__floatunsidf",
                              dbl, {x});
      break;
    case Instruction::FCmp: {
      if (x->getType() != dbl)
        break;
      auto predicate = cast<FCmpInst>(i)->getPredicate();
      if (predicate == CmpInst::FCMP_FALSE || predicate == CmpInst::FCMP_TRUE) {
        replacement = b.getInt1(predicate == CmpInst::FCMP_TRUE);
        break;
      }
      Value *y = i->getOperand(1);
      Value *unordered = b.CreateICmpNE(libcall("__unorddf2", b.getInt32Ty(), {x, y}),
                                        b.getInt32(0));
      CmpInst::Predicate relation = CmpInst::BAD_ICMP_PREDICATE;
      switch (predicate) {
      case CmpInst::FCMP_OEQ: case CmpInst::FCMP_UEQ: relation = CmpInst::ICMP_EQ; break;
      case CmpInst::FCMP_OGT: case CmpInst::FCMP_UGT: relation = CmpInst::ICMP_SGT; break;
      case CmpInst::FCMP_OGE: case CmpInst::FCMP_UGE: relation = CmpInst::ICMP_SGE; break;
      case CmpInst::FCMP_OLT: case CmpInst::FCMP_ULT: relation = CmpInst::ICMP_SLT; break;
      case CmpInst::FCMP_OLE: case CmpInst::FCMP_ULE: relation = CmpInst::ICMP_SLE; break;
      case CmpInst::FCMP_ONE: case CmpInst::FCMP_UNE: relation = CmpInst::ICMP_NE; break;
      case CmpInst::FCMP_ORD: replacement = b.CreateNot(unordered); break;
      case CmpInst::FCMP_UNO: replacement = unordered; break;
      default: llvm_unreachable("invalid floating-point predicate");
      }
      if (relation != CmpInst::BAD_ICMP_PREDICATE) {
        Value *orderedResult = b.CreateICmp(
            relation, libcall("__ledf2", b.getInt32Ty(), {x, y}), b.getInt32(0));
        replacement = CmpInst::isUnordered(predicate)
                          ? b.CreateOr(unordered, orderedResult)
                          : b.CreateAnd(b.CreateNot(unordered), orderedResult);
      }
      break;
    }
    default:
      break;
    }
    if (replacement) {
      i->replaceAllUsesWith(replacement);
      i->eraseFromParent();
    }
  }
}

// Keep checked arithmetic in the backend's scalar SSA representation.
static void lowerScalarIntrinsics(Function &f) {
  SmallVector<IntrinsicInst *, 8> operations;
  for (auto &block : f)
    for (auto &instruction : block)
      if (auto *intrinsic = dyn_cast<IntrinsicInst>(&instruction)) {
        auto id = intrinsic->getIntrinsicID();
        switch (id) {
        case Intrinsic::smin:
        case Intrinsic::smax:
        case Intrinsic::umin:
        case Intrinsic::umax:
        case Intrinsic::abs:
        case Intrinsic::usub_sat:
        case Intrinsic::bswap:
        case Intrinsic::ctlz:
        case Intrinsic::fshl:
        case Intrinsic::fshr:
          if (intrinsic->getType()->isIntegerTy(64))
            operations.push_back(intrinsic);
          break;
        case Intrinsic::scmp:
        case Intrinsic::ucmp:
          if (intrinsic->getArgOperand(0)->getType()->isIntegerTy(64))
            operations.push_back(intrinsic);
          break;
        case Intrinsic::uadd_sat:
          if (scalar(intrinsic->getType()) || intrinsic->getType()->isIntegerTy(64))
            operations.push_back(intrinsic);
          break;
        case Intrinsic::uadd_with_overflow:
          if (auto *type = intrinsic->getArgOperand(0)->getType();
              scalar(type) || type->isIntegerTy(64))
            operations.push_back(intrinsic);
          break;
        case Intrinsic::umul_with_overflow:
          if (auto *type = intrinsic->getArgOperand(0)->getType();
              type->isIntegerTy(32) || type->isIntegerTy(64))
            operations.push_back(intrinsic);
          break;
        default:
          break;
        }
      }
  for (auto *operation : operations) {
    IRBuilder<> builder(operation);
    Value *lhs = operation->getArgOperand(0);
    Value *rhs = operation->arg_size() > 1 ? operation->getArgOperand(1) : nullptr;
    Type *type = lhs->getType();
    Value *result = nullptr;
    Value *overflow = nullptr;
    auto id = operation->getIntrinsicID();
    switch (id) {
    case Intrinsic::smin:
    case Intrinsic::smax:
    case Intrinsic::umin:
    case Intrinsic::umax: {
      auto predicate = id == Intrinsic::smin ? CmpInst::ICMP_SLT :
                       id == Intrinsic::smax ? CmpInst::ICMP_SGT :
                       id == Intrinsic::umin ? CmpInst::ICMP_ULT :
                                               CmpInst::ICMP_UGT;
      result = builder.CreateSelect(builder.CreateICmp(predicate, lhs, rhs), lhs, rhs);
      break;
    }
    case Intrinsic::scmp:
    case Intrinsic::ucmp: {
      Type *resultType = operation->getType();
      Value *less = builder.CreateICmp(id == Intrinsic::scmp ? CmpInst::ICMP_SLT :
                                                               CmpInst::ICMP_ULT,
                                       lhs, rhs);
      Value *greater = builder.CreateICmpNE(lhs, rhs);
      result = builder.CreateSelect(less, ConstantInt::getSigned(resultType, -1),
                                    builder.CreateZExtOrTrunc(greater, resultType));
      break;
    }
    case Intrinsic::abs:
      result = builder.CreateSelect(builder.CreateICmpSLT(lhs, ConstantInt::get(type, 0)),
                                    builder.CreateNeg(lhs), lhs);
      break;
    case Intrinsic::usub_sat:
      result = builder.CreateSelect(builder.CreateICmpULT(lhs, rhs),
                                    ConstantInt::get(type, 0),
                                    builder.CreateSub(lhs, rhs));
      break;
    case Intrinsic::bswap:
    case Intrinsic::ctlz: {
      Value *high = builder.CreateTrunc(builder.CreateLShr(lhs, 32), builder.getInt32Ty());
      Value *low = builder.CreateTrunc(lhs, builder.getInt32Ty());
      if (id == Intrinsic::bswap) {
        high = builder.CreateIntrinsic(builder.getInt32Ty(), id, {high});
        low = builder.CreateIntrinsic(builder.getInt32Ty(), id, {low});
        result = builder.CreateOr(builder.CreateShl(builder.CreateZExt(low, type), 32),
                                  builder.CreateZExt(high, type));
      } else {
        Value *highCount = builder.CreateIntrinsic(builder.getInt32Ty(), id,
                                                   {high, builder.getFalse()});
        Value *lowCount = builder.CreateIntrinsic(builder.getInt32Ty(), id,
                                                  {low, builder.getFalse()});
        result = builder.CreateZExt(
            builder.CreateSelect(builder.CreateICmpEQ(high, builder.getInt32(0)),
                                 builder.CreateAdd(lowCount, builder.getInt32(32)),
                                 highCount), type);
      }
      break;
    }
    case Intrinsic::fshl:
    case Intrinsic::fshr: {
      Value *amount = builder.CreateAnd(operation->getArgOperand(2), builder.getInt64(63));
      Value *complement = builder.CreateAnd(builder.CreateNeg(amount), builder.getInt64(63));
      Value *left = builder.CreateShl(lhs, id == Intrinsic::fshl ? amount : complement);
      Value *right = builder.CreateLShr(rhs, id == Intrinsic::fshl ? complement : amount);
      result = builder.CreateSelect(builder.CreateICmpEQ(amount, builder.getInt64(0)),
                                    id == Intrinsic::fshl ? lhs : rhs,
                                    builder.CreateOr(left, right));
      break;
    }
    case Intrinsic::uadd_sat:
    case Intrinsic::uadd_with_overflow:
      result = builder.CreateAdd(lhs, rhs);
      overflow = builder.CreateICmpULT(result, lhs);
      if (id == Intrinsic::uadd_sat)
        result = builder.CreateSelect(overflow, Constant::getAllOnesValue(type), result);
      break;
    case Intrinsic::umul_with_overflow: {
      if (type->isIntegerTy(64)) {
        Value *divisor = builder.CreateSelect(
            builder.CreateICmpEQ(rhs, builder.getInt64(0)), builder.getInt64(1), rhs);
        result = builder.CreateMul(lhs, rhs);
        overflow = builder.CreateICmpUGT(
            lhs, builder.CreateUDiv(Constant::getAllOnesValue(type), divisor));
        break;
      }
      Value *product = builder.CreateMul(builder.CreateZExt(lhs, builder.getInt64Ty()),
                                        builder.CreateZExt(rhs, builder.getInt64Ty()));
      result = builder.CreateTrunc(product, type);
      Value *high = builder.CreateLShr(product, 32);
      overflow = builder.CreateICmpNE(high, builder.getInt64(0));
      break;
    }
    default:
      llvm_unreachable("unexpected scalar intrinsic");
    }
    if (operation->getType()->isStructTy()) {
      if (!llvm::all_of(operation->users(), [](User *user) {
            return isa<ExtractValueInst>(user);
          }))
        continue;
      while (!operation->use_empty()) {
        auto *extract = cast<ExtractValueInst>(*operation->user_begin());
        extract->replaceAllUsesWith(extract->getIndices().front() == 0 ? result : overflow);
        extract->eraseFromParent();
      }
    } else {
      operation->replaceAllUsesWith(result);
    }
    operation->eraseFromParent();
  }
}

int main(int argc, char **argv) {
  cl::ParseCommandLineOptions(argc, argv, "LLVM IR -> Symphony assembly\n");
  LLVMContext context;
  SMDiagnostic diagnostic;
  auto module = parseIRFile(Input, diagnostic, context);
  if (!module) {
    diagnostic.print(argv[0], errs());
    return 1;
  }
  if (verifyModule(*module, &errs()))
    return 1;
  try {
    for (StringRef option : DataAliases) {
      auto [symbol, target] = option.split(':');
      auto [object, offsetText] = target.split(':');
      uint64_t offset;
      if (symbol.empty() || object.empty() || offsetText.getAsInteger(0, offset))
        fail("invalid --data-alias: " + option.str());
      auto *decl = module->getNamedGlobal(symbol);
      if (!decl)
        continue;
      auto *storage = module->getNamedGlobal(object);
      if (!decl->isDeclaration() || decl->getAddressSpace() || decl->isThreadLocal() ||
          !storage || storage->isDeclaration() || storage->getAddressSpace() ||
          storage->isThreadLocal() || !storage->getValueType()->isSized() ||
          !decl->getValueType()->isSized())
        fail("invalid objects for --data-alias: " + option.str());
      const auto &layout = module->getDataLayout();
      auto bytes = layout.getTypeAllocSize(storage->getValueType());
      auto span = layout.getTypeStoreSize(decl->getValueType());
      if (bytes.isScalable() || span.isScalable() || offset >= bytes.getFixedValue() ||
          span.getFixedValue() > bytes.getFixedValue() - offset)
        fail("--data-alias is outside its target object: " + option.str());
      auto *index = ConstantInt::get(Type::getInt64Ty(context), offset);
      auto *address = ConstantExpr::getGetElementPtr(Type::getInt8Ty(context), storage, index);
      auto *alias = GlobalAlias::create(decl->getValueType(), 0,
                                        GlobalValue::ExternalLinkage, "", address,
                                        module.get());
      alias->takeName(decl);
      decl->replaceAllUsesWith(alias);
      decl->eraseFromParent();
    }
    std::set<StringRef> mappedSections;
    SmallVector<SectionRule, 16> rules;
    for (StringRef option : SectionBoundOptions) {
      auto [sections, names] = option.split(':');
      auto [start, stop] = names.split(':');
      if (sections.empty() || start.empty() || stop.empty() || stop.contains(':'))
        fail("invalid --section-bounds mapping: " + option.str());
      auto &rule = rules.emplace_back(SectionRule{{}, start, stop});
      sections.split(rule.sections, ',');
      for (StringRef section : rule.sections)
        if (section.empty() || !mappedSections.insert(section).second)
          fail("invalid or repeated section in --section-bounds: " + option.str());
    }
    SmallVector<GlobalValue *, 8> sectionRoots;
    for (auto &g : module->globals())
      if (g.hasInitializer() && (mappedSections.count(g.getSection()) ||
                                 automaticBounds(*module, g.getSection())))
        sectionRoots.push_back(&g);
    if (!sectionRoots.empty())
      appendToCompilerUsed(*module, sectionRoots);
    for (auto &f : *module)
      lowerDouble(f);
    internalizeModule(
        *module, [](const GlobalValue &v) {
          return v.getName() == Entry || v.getName() == InitialStack ||
                 v.getName() == ExceptionHandler;
        });
    legacy::PassManager cleanup;
    cleanup.add(createGlobalDCEPass());
    cleanup.run(*module);
    // These lists are liveness roots for GlobalDCE, not runtime data.
    // Remove the lists only once their referenced symbols have survived DCE.
    for (StringRef name : {"llvm.used", "llvm.compiler.used"}) {
      if (auto *list = module->getNamedGlobal(name)) {
        if (!list->use_empty())
          fail("unexpected reference to " + name.str());
        list->eraseFromParent();
      }
    }
    // Clang O0 may emit unused i64 casts for i32 conditional expressions.
    // Remove only trivially dead instructions, preserving calls, volatile loads
    // and other effects. This does not add support for live 64-bit arithmetic.
    for (auto &f : *module) {
      lowerScalarIntrinsics(f);
      SmallVector<WeakTrackingVH, 16> dead;
      for (auto &b : f)
        for (auto &i : b)
          if (isInstructionTriviallyDead(&i))
            dead.push_back(&i);
      RecursivelyDeleteTriviallyDeadInstructions(dead);
    }
    S result = Backend(*module).run(rules, mappedSections);
    std::error_code ec;
    raw_fd_ostream out(Output, ec);
    if (ec) {
      errs() << "cannot open output: " << ec.message() << "\n";
      return 1;
    }
    out << result;
  } catch (const std::exception &e) {
    errs() << "llvm2symphony: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
