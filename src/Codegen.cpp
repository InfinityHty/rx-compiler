#include "Codegen.h"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace {

using Asm = AssemblyBaseInstruction;
using Type = IRBaseType;
constexpr std::array<RegName, 8> ArgumentRegisters{a0, a1, a2, a3, a4, a5, a6, a7};
const Type BooleanType{Type::I1};
const Type IntegerType{Type::I32};
const Type PointerType{Type::Ptr};

// size上取整至alignment的倍数
uint64_t AlignUp(uint64_t size, uint32_t alignment){
    const uint64_t mask = alignment - 1;
    return (size + mask) & ~mask;
}

uint32_t LayoutSize(uint64_t size) {
    if(size > std::numeric_limits<uint32_t>::max())
        throw std::runtime_error("stack or object size exceeds RV32 address space");
    return static_cast<uint32_t>(size);
}

bool FitsImmediate(uint32_t value) {
    const auto signed_value = static_cast<int32_t>(value);
    return signed_value >= -2048 && signed_value <= 2047;
}

bool IsByte(Type::Type type) {
    return type == Type::I1 || type == Type::I8;
}

bool IsAggregate(const Type& type) {
    return type.type == Type::Struct || type.type == Type::Array || type.type == Type::Vec;
}

bool IsBuiltin(const SymbolPath& path) {
    return path.size() == 1 &&
           (path.front() == "get_i32" || path.front() == "print_i32" || path.front() == "println_i32");
}

std::optional<Asm::OpType> ArithmeticOp(IRInstruction::OpType op) {
    switch(op) {
        case IRInstruction::Add: return Asm::Add;
        case IRInstruction::Sub: return Asm::Sub;
        case IRInstruction::Mul: return Asm::Mul;
        case IRInstruction::Sdiv: return Asm::Div;
        case IRInstruction::Udiv: return Asm::Divu;
        case IRInstruction::Srem: return Asm::Rem;
        case IRInstruction::Urem: return Asm::Remu;
        case IRInstruction::And: return Asm::And;
        case IRInstruction::Or: return Asm::Or;
        case IRInstruction::Xor: return Asm::Xor;
        case IRInstruction::Shl: return Asm::Sll;
        case IRInstruction::Lshr: return Asm::Srl;
        case IRInstruction::Ashr: return Asm::Sra;
        default: return std::nullopt;
    }
}

} // namespace

void Codegen::AssemblyBlock::Arithmetic(Asm::OpType op, RegName dst, RegName lhs,
                                        RegName rhs, uint32_t imm) {
    instructions.push_back(std::make_shared<ArithmeticAssemblyInstruction>(op, dst, lhs, rhs, imm));
}

void Codegen::AssemblyBlock::AddOffset(RegName dst, RegName base, uint32_t offset) {
    if(offset == 0 && dst == base) return;
    if(FitsImmediate(offset)) {
        Arithmetic(Asm::Addi, dst, base, zero, offset);
    } else {
        Arithmetic(Asm::Li, t6, zero, zero, offset);
        Arithmetic(Asm::Add, dst, base, t6);
    }
}

void Codegen::AssemblyBlock::Load(RegName dst, RegName base, uint32_t offset, Type::Type type) {
    if(!FitsImmediate(offset)) {
        AddOffset(t6, base, offset);
        base = t6;
        offset = 0;
    }
    const auto op = IsByte(type) ? Asm::Lbu : Asm::Lw;
    instructions.push_back(std::make_shared<MemoryAssemblyInstruction>(op, dst, base, zero, offset));
}

void Codegen::AssemblyBlock::Store(RegName src, RegName base, uint32_t offset, Type::Type type) {
    if(!FitsImmediate(offset)) {
        AddOffset(t6, base, offset);
        base = t6;
        offset = 0;
    }
    const auto op = IsByte(type) ? Asm::Sb : Asm::Sw;
    instructions.push_back(std::make_shared<MemoryAssemblyInstruction>(op, zero, base, src, offset));
}

void Codegen::AssemblyBlock::Control(Asm::OpType op, const std::string& label, RegName rs1) {
    instructions.push_back(std::make_shared<ControlAssemblyInstruction>(op, zero, rs1, zero, 0, label));
}

void Codegen::AssemblyBlock::Copy(uint32_t size) {
    Arithmetic(Asm::Li, a2, zero, zero, size);
    Control(Asm::Call, "memmove");
}

void Codegen::BuildAssemblyCode(IRBuilder &ir){
    decltype(functions) assembled;
    structs.clear();
    // 1.记录所有结构体和其中每个元素占据的空间大小
    for(const auto &ir_struct : ir.structs){
        MakeAligned(ir_struct.first, ir);
    }
    // 2.扫描每个函数
    for(const auto& ir_function : ir.functions){
        if(IsBuiltin(ir_function.first)) continue;
        auto as_function = std::make_shared<AssemblyFunction>();
        std::string func_name = EncodeLabel(ir_function.first);
        assembled.emplace(func_name, as_function); // 登记函数
        const auto& basic_blocks = ir_function.second->basic_blocks;
        if(basic_blocks.find(0) == basic_blocks.end())
            throw std::runtime_error(func_name + " has no entry block");
        // 统计整个function要分配多少栈内存，直接把栈分配算好
        const auto frame = BuildFrameLayout(*ir_function.second, ir);
        as_function->prologue = BuildPrologue(frame, ir);
        for(const auto& ir_block : basic_blocks){
            auto as_block = std::make_shared<AssemblyBlock>();
            as_block->label = BlockLabel(func_name, ir_block.second->id);
            // 用 map 的键保持入口块在最前，用块自身的 id 生成跳转标签。
            as_function->blocks.emplace(ir_block.first, as_block);
            for(const auto& ir_instruction : ir_block.second->instructions){
                BuildInstruction(*ir_instruction, *as_block, frame, ir, func_name, ir_block.second->id);
            }
        }
        as_function->epilogue = BuildEpilogue(frame);
    }
    functions = std::move(assembled);
}

void Codegen::PrintAssemblyCode(std::ostream &out){
    out << R"(.rodata
rx.fmt.int:
  .asciz "%d"
rx.fmt.line:
  .asciz "%d\n"
.text
.globl main
main:
  addi sp, sp, -16
  sw ra, 12(sp)
  call )" << EncodeLabel({"main"}) << R"(
  li a0, 0
  lw ra, 12(sp)
  addi sp, sp, 16
  ret
)" << EncodeLabel({"get_i32"}) << R"(:
  addi sp, sp, -16
  sw ra, 12(sp)
  sw zero, 8(sp)
  la a0, rx.fmt.int
  addi a1, sp, 8
  call scanf
  lw a0, 8(sp)
  lw ra, 12(sp)
  addi sp, sp, 16
  ret
)";

    const auto print = [&](const char* name, const char* format) {
        out << EncodeLabel({name}) << R"(:
  addi sp, sp, -16
  sw ra, 12(sp)
  mv a1, a0
  la a0, )" << format << R"(
  call printf
  lw ra, 12(sp)
  addi sp, sp, 16
  ret
)";
    };
    print("print_i32", "rx.fmt.int");
    print("println_i32", "rx.fmt.line");
    // 主体部分
    for(const auto& func : functions){
        out << func.first << ":\n";
        for(const auto& ins : func.second->prologue->instructions){
            ins->PrintInstruction(out);
        }
        for(const auto& block : func.second->blocks){
            out << block.second->label << ":\n";
            for(const auto& ins : block.second->instructions){
                ins->PrintInstruction(out);
            }
        }
        out << func.first << ".ret:\n";
        for(const auto& ins : func.second->epilogue->instructions){
            ins->PrintInstruction(out);
        }
    }
}

// Tools
Codegen::TypeLayout Codegen::GetLayout(const IRBaseType &type, const IRBuilder &ir){
    switch(type.type){
    case IRBaseType::I1:
    case IRBaseType::I8:
        return {1, 1};
    case IRBaseType::I32:
    case IRBaseType::Ptr:
        return {4, 4};
    case IRBaseType::Struct: {
        const auto &layout = MakeAligned(static_cast<const IRStructType &>(type).name, ir);
        return {layout.total_size, layout.alignment_unit};
    }
    case IRBaseType::Array: {
        const auto &array = static_cast<const IRArrayType &>(type);
        const auto element = GetLayout(*array.element, ir);
        return {LayoutSize(uint64_t(array.length) * element.size), element.alignment};
    }
    case IRBaseType::Vec:
        return {12, 4};
    case IRBaseType::Void:
        return {0, 1};
    }
    throw std::runtime_error("unknown IR type");
}

// 结构体内部对齐
const Codegen::AssemblyStruct &Codegen::MakeAligned(const std::string &name, const IRBuilder &ir){
    const auto found = structs.find(name);
    if(found != structs.end()) return *found->second;

    const auto &fields = ir.structs.at(name)->fields;
    auto as_struct = std::make_shared<AssemblyStruct>();
    as_struct->num = static_cast<int>(fields.size());
    as_struct->alignment_unit = 1;
    as_struct->separate_size.reserve(fields.size());
    as_struct->offset.reserve(fields.size());

    uint64_t size = 0;
    for(const auto &field : fields){
        const auto layout = GetLayout(*field, ir);
        size = AlignUp(size, layout.alignment);
        as_struct->offset.push_back(LayoutSize(size));
        as_struct->separate_size.push_back(layout.size);
        size += layout.size;
        as_struct->alignment_unit = std::max(as_struct->alignment_unit, layout.alignment);
    }
    as_struct->total_size = LayoutSize(AlignUp(size, as_struct->alignment_unit));
    return *structs.emplace(name, std::move(as_struct)).first->second;
}

std::string Codegen::IntToString(BlockID id){
    std::string ans{};
    if(id == 0) return "0";
    while(id != 0){
        ans = char(id % 10 + '0') + ans;
        id /= 10;
    }
    return ans;
}

std::string Codegen::EncodeLabel(const SymbolPath& func_name){
    std::string label = "rx.fn";
    for(const auto& segment : func_name){
        label += "." + std::to_string(segment.size()) + "_" + segment;
    }
    return label;
}

std::string Codegen::BlockLabel(const std::string& function, BlockID id){
    return function + ".block." + IntToString(id);
}

Codegen::FrameLayout Codegen::BuildFrameLayout(const IRBuilder::IRFunction& function,
                                               const IRBuilder& ir) {
    FrameLayout frame{};
    size_t outgoing_words = 0;
    for(const auto& entry : function.basic_blocks) {
        for(const auto& inst : entry.second->instructions) {
            if(inst->op != IRInstruction::Call) continue;
            const auto& call = static_cast<const CallInstruction&>(*inst);
            const auto words = call.params.size() + IsAggregate(*call.return_type);
            outgoing_words = std::max(outgoing_words, words);
        }
    }

    uint64_t offset = outgoing_words > ArgumentRegisters.size()
        ? uint64_t(outgoing_words - ArgumentRegisters.size()) * 4 : 0;
    const auto reserve = [&](TypeLayout layout) {
        offset = AlignUp(offset, layout.alignment);
        const auto start = LayoutSize(offset);
        offset += std::max(layout.size, uint32_t{1});
        return start;
    };
    const auto reserve_symbol = [&](SymbolID id, const Type& type) {
        const auto start = reserve(GetLayout(type, ir));
        frame.symbols.emplace(id, start);
        return start;
    };

    if(IsAggregate(*function.return_type)) frame.result_address = reserve({4, 4});

    std::vector<SymbolID> params;
    params.reserve(function.params.size());
    for(const auto& param : function.params) params.push_back(param.first);
    std::sort(params.begin(), params.end());
    frame.params.reserve(params.size());
    for(const auto id : params) {
        const auto& type = *function.params.at(id);
        const auto start = reserve_symbol(id, type);
        std::optional<uint32_t> source_address;
        if(IsAggregate(type)) source_address = reserve({4, 4});
        frame.params.push_back({start, source_address, &type});
    }

    for(const auto& entry : function.basic_blocks) {
        for(const auto& inst : entry.second->instructions) {
            switch(inst->op) {
                case IRInstruction::Alloca: {
                    const auto& item = static_cast<const AllocateInstruction&>(*inst);
                    frame.slots.emplace(item.id, AddressSlot{reserve(GetLayout(*item.type, ir)), false});
                    break;
                }
                case IRInstruction::Getelementptr: {
                    const auto& item = static_cast<const GetElementPointerInstruction&>(*inst);
                    frame.slots.emplace(item.target, AddressSlot{reserve({4, 4}), true});
                    break;
                }
                case IRInstruction::Load: {
                    const auto& item = static_cast<const LoadInstruction&>(*inst);
                    reserve_symbol(item.symbol_id, *item.value_type);
                    break;
                }
                case IRInstruction::ICmp:
                    reserve_symbol(static_cast<const CompareInstruction&>(*inst).id, BooleanType);
                    break;
                case IRInstruction::ZExt:
                    reserve_symbol(static_cast<const ZeroExtendInstruction&>(*inst).id, IntegerType);
                    break;
                case IRInstruction::Call: {
                    const auto& item = static_cast<const CallInstruction&>(*inst);
                    if(item.return_type->type != Type::Void) reserve_symbol(item.id, *item.return_type);
                    break;
                }
                default:
                    if(ArithmeticOp(inst->op)) {
                        const auto& item = static_cast<const ArithmeticInstruction&>(*inst);
                        reserve_symbol(item.id, *item.type);
                    }
                    break;
            }
        }
    }
    frame.size = LayoutSize(AlignUp(offset + 4, 16));
    return frame;
}

std::shared_ptr<Codegen::AssemblyBlock> Codegen::BuildPrologue(const FrameLayout& frame,
                                                             const IRBuilder& ir){
    auto prologue_block = std::make_shared<AssemblyBlock>();
    prologue_block->AddOffset(sp, sp, 0u - frame.size);
    prologue_block->Store(ra, sp, frame.size - 4, Type::Ptr);
    // 所有函数参数存入stack
    if(frame.result_address) prologue_block->Store(a0, sp, *frame.result_address, Type::Ptr);

    size_t word = frame.result_address.has_value();
    for(const auto& param : frame.params) {
        RegName src;
        if(word < ArgumentRegisters.size()) {
            src = ArgumentRegisters[word];
        } else {
            const auto offset = LayoutSize(frame.size + uint64_t(word - ArgumentRegisters.size()) * 4);
            prologue_block->Load(t0, sp, offset, Type::I32);
            src = t0;
        }
        if(param.source_address)
            prologue_block->Store(src, sp, *param.source_address, Type::Ptr);
        else
            prologue_block->Store(src, sp, param.offset, param.type->type);
        ++word;
    }

    // Save every incoming argument before memmove can clobber argument registers.
    for(const auto& param : frame.params) {
        if(!param.source_address) continue;
        const auto size = GetLayout(*param.type, ir).size;
        if(size == 0) continue;
        prologue_block->AddOffset(a0, sp, param.offset);
        prologue_block->Load(a1, sp, *param.source_address, Type::Ptr);
        prologue_block->Copy(size);
    }
    return prologue_block;
}

std::shared_ptr<Codegen::AssemblyBlock> Codegen::BuildEpilogue(const FrameLayout& frame){
    auto epilogue_block = std::make_shared<AssemblyBlock>();
    epilogue_block->Load(ra, sp, frame.size - 4, Type::Ptr);
    epilogue_block->AddOffset(sp, sp, frame.size);
    epilogue_block->Control(Asm::Ret);
    return epilogue_block;
}

Codegen::MemoryLocation Codegen::ResolveAddress(const IRAddress& address, RegName scratch,
                                               AssemblyBlock& block, const FrameLayout& frame) {
    if(address.kind == IRAddress::Symbol) {
        block.Load(scratch, sp, frame.symbols.at(address.id), Type::Ptr);
        return {scratch, 0};
    }
    const auto& slot = frame.slots.at(address.id);
    if(!slot.holds_address) return {sp, slot.offset};
    block.Load(scratch, sp, slot.offset, Type::Ptr);
    return {scratch, 0};
}

void Codegen::EmitAddress(const IRAddress& address, RegName dst, AssemblyBlock& block,
                          const FrameLayout& frame) {
    const auto [base, offset] = ResolveAddress(address, dst, block, frame);
    block.AddOffset(dst, base, offset);
}

void Codegen::EmitScalar(const IRValue& value, RegName dst, AssemblyBlock& block,
                         const FrameLayout& frame, const IRBuilder& ir) {
    if(value.size_of) {
        block.Arithmetic(Asm::Li, dst, zero, zero, GetLayout(*value.size_of, ir).size);
    } else if(value.is_imm) {
        block.Arithmetic(Asm::Li, dst, zero, zero, value.imm);
    } else if(value.address) {
        const auto [base, offset] = ResolveAddress(*value.address, dst, block, frame);
        if(value.is_ptr)
            block.Load(dst, base, offset, value.type->type);
        else
            block.AddOffset(dst, base, offset);
    } else if(value.is_symbol) {
        block.Load(dst, sp, frame.symbols.at(value.symbol_id), value.type->type);
    } else {
        throw std::runtime_error("missing scalar operand");
    }
}

void Codegen::EmitAggregateAddress(const IRValue& value, RegName dst, AssemblyBlock& block,
                                   const FrameLayout& frame) {
    if(value.address)
        EmitAddress(*value.address, dst, block, frame);
    else if(value.is_symbol)
        block.AddOffset(dst, sp, frame.symbols.at(value.symbol_id));
    else
        throw std::runtime_error("missing aggregate operand");
}

void Codegen::EmitElementAddress(const GetElementPointerInstruction& inst, AssemblyBlock& block,
                                 const FrameLayout& frame, const IRBuilder& ir) {
    EmitAddress(inst.start, t0, block, frame);
    const Type* type = inst.type.get();
    uint32_t constant_offset = 0;
    for(size_t i = 0; i < inst.index.size(); ++i) {
        const auto& index = inst.index[i];
        if(i != 0 && type->type != Type::Array) {
            if(!index.is_imm) throw std::runtime_error("nonconstant struct field index");
            if(type->type == Type::Struct) {
                const auto& name = static_cast<const IRStructType&>(*type).name;
                constant_offset += MakeAligned(name, ir).offset.at(index.imm);
                type = ir.structs.at(name)->fields.at(index.imm).get();
            } else if(type->type == Type::Vec && index.imm < 3) {
                constant_offset += index.imm * 4;
                type = index.imm == 0 ? &PointerType : &IntegerType;
            } else {
                throw std::runtime_error("invalid aggregate field index");
            }
            continue;
        }

        if(i != 0) type = static_cast<const IRArrayType&>(*type).element.get();
        const auto stride = GetLayout(*type, ir).size;
        if(index.is_imm) {
            constant_offset += index.imm * stride;
        } else if(stride != 0) {
            EmitScalar(index, t1, block, frame, ir);
            if(stride == 2 || stride == 4 || stride == 8) {
                const auto shift = stride == 2 ? 1 : (stride == 4 ? 2 : 3);
                block.Arithmetic(Asm::Slli, t1, t1, zero, shift);
            } else if(stride != 1) {
                block.Arithmetic(Asm::Li, t2, zero, zero, stride);
                block.Arithmetic(Asm::Mul, t1, t1, t2);
            }
            block.Arithmetic(Asm::Add, t0, t0, t1);
        }
    }
    block.AddOffset(t0, t0, constant_offset);
    block.Store(t0, sp, frame.slots.at(inst.target).offset, Type::Ptr);
}

void Codegen::EmitCall(const CallInstruction& inst, AssemblyBlock& block, const FrameLayout& frame,
                       const IRBuilder& ir) {
    const auto& type = *inst.return_type;
    const bool aggregate_result = IsAggregate(type);
    size_t word = 0;
    if(aggregate_result) {
        block.AddOffset(a0, sp, frame.symbols.at(inst.id));
        ++word;
    }
    for(const auto& arg : inst.params) {
        const bool in_register = word < ArgumentRegisters.size();
        const auto dst = in_register ? ArgumentRegisters[word] : t0;
        if(IsAggregate(*arg.type))
            EmitAggregateAddress(arg, dst, block, frame);
        else
            EmitScalar(arg, dst, block, frame, ir);
        if(!in_register)
            block.Store(dst, sp, LayoutSize(uint64_t(word - ArgumentRegisters.size()) * 4), Type::I32);
        ++word;
    }
    block.Control(Asm::Call, inst.is_external ? inst.name.front() : EncodeLabel(inst.name));
    if(!aggregate_result && type.type != Type::Void)
        block.Store(a0, sp, frame.symbols.at(inst.id), type.type);
}

void Codegen::BuildInstruction(const IRInstruction& inst, AssemblyBlock& block, const FrameLayout& frame,
                               const IRBuilder& ir, const std::string& function, BlockID block_id) {
    if(const auto op = ArithmeticOp(inst.op)) {
        const auto& item = static_cast<const ArithmeticInstruction&>(inst);
        EmitScalar(item.left, t0, block, frame, ir);
        EmitScalar(item.right, t1, block, frame, ir);
        block.Arithmetic(*op, t0, t0, t1);
        block.Store(t0, sp, frame.symbols.at(item.id), item.type->type);
        return;
    }

    switch(inst.op) {
        case IRInstruction::Alloca:
            return;
        case IRInstruction::Load: {
            const auto& item = static_cast<const LoadInstruction&>(inst);
            const auto& type = *item.value_type;
            const auto dst = frame.symbols.at(item.symbol_id);
            if(IsAggregate(type)) {
                const auto size = GetLayout(type, ir).size;
                if(size == 0) return;
                block.AddOffset(a0, sp, dst);
                EmitAddress(item.address, a1, block, frame);
                block.Copy(size);
            } else {
                const auto [base, offset] = ResolveAddress(item.address, t0, block, frame);
                block.Load(t0, base, offset, type.type);
                block.Store(t0, sp, dst, type.type);
            }
            return;
        }
        case IRInstruction::Store: {
            const auto& item = static_cast<const StoreInstruction&>(inst);
            const auto& type = *item.value.type;
            if(IsAggregate(type)) {
                const auto size = GetLayout(type, ir).size;
                if(size == 0) return;
                EmitAddress(item.address, a0, block, frame);
                EmitAggregateAddress(item.value, a1, block, frame);
                block.Copy(size);
            } else {
                EmitScalar(item.value, t1, block, frame, ir);
                const auto [base, offset] = ResolveAddress(item.address, t0, block, frame);
                block.Store(t1, base, offset, type.type);
            }
            return;
        }
        case IRInstruction::Getelementptr:
            EmitElementAddress(static_cast<const GetElementPointerInstruction&>(inst), block, frame, ir);
            return;
        case IRInstruction::ICmp: {
            const auto& item = static_cast<const CompareInstruction&>(inst);
            using Cmp = CompareInstruction;
            const auto pred = item.cmp_type;
            EmitScalar(item.left, t0, block, frame, ir);
            EmitScalar(item.right, t1, block, frame, ir);
            if(pred == Cmp::Eq || pred == Cmp::Neq) {
                block.Arithmetic(Asm::Xor, t0, t0, t1);
                if(pred == Cmp::Eq)
                    block.Arithmetic(Asm::Sltiu, t0, t0, zero, 1);
                else
                    block.Arithmetic(Asm::Sltu, t0, zero, t0);
            } else {
                const auto op = pred >= Cmp::Ult ? Asm::Sltu : Asm::Slt;
                const bool swap_operands = pred == Cmp::Sgt || pred == Cmp::Ugt ||
                                           pred == Cmp::Sle || pred == Cmp::Ule;
                const bool invert = pred == Cmp::Sge || pred == Cmp::Uge ||
                                    pred == Cmp::Sle || pred == Cmp::Ule;
                block.Arithmetic(op, t0, swap_operands ? t1 : t0, swap_operands ? t0 : t1);
                if(invert) block.Arithmetic(Asm::Xori, t0, t0, zero, 1);
            }
            block.Store(t0, sp, frame.symbols.at(item.id), Type::I1);
            return;
        }
        case IRInstruction::ZExt: {
            const auto& item = static_cast<const ZeroExtendInstruction&>(inst);
            EmitScalar(item.value, t0, block, frame, ir);
            block.Store(t0, sp, frame.symbols.at(item.id), Type::I32);
            return;
        }
        case IRInstruction::Br: {
            const auto& item = static_cast<const BranchInstruction&>(inst);
            block.Control(Asm::Tail, BlockLabel(function, item.next_block));
            return;
        }
        case IRInstruction::CondBr: {
            const auto& item = static_cast<const ConditionBranchInstruction&>(inst);
            const auto false_path = BlockLabel(function, block_id) + ".false";
            EmitScalar(item.cond, t0, block, frame, ir);
            block.Control(Asm::Beq, false_path, t0);
            block.Control(Asm::Tail, BlockLabel(function, item.true_block));
            block.Control(Asm::Label, false_path);
            block.Control(Asm::Tail, BlockLabel(function, item.false_block));
            return;
        }
        case IRInstruction::Call:
            EmitCall(static_cast<const CallInstruction&>(inst), block, frame, ir);
            return;
        case IRInstruction::Ret: {
            const auto& item = static_cast<const ReturnInstruction&>(inst);
            if(frame.result_address) {
                const auto size = GetLayout(*item.return_value.type, ir).size;
                if(size != 0) {
                    block.Load(a0, sp, *frame.result_address, Type::Ptr);
                    EmitAggregateAddress(item.return_value, a1, block, frame);
                    block.Copy(size);
                }
            } else if(item.return_value.type && item.return_value.type->type != Type::Void) {
                EmitScalar(item.return_value, a0, block, frame, ir);
            }
            block.Control(Asm::Tail, function + ".ret");
            return;
        }
        default:
            throw std::runtime_error("unknown IR instruction in " + BlockLabel(function, block_id));
    }
}
