#include "IR.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string llvmFunctionName(const SymbolPath& path) {
    if(path.empty()) throw std::runtime_error("function has an empty symbol path");
    if(path.size() == 1 && path.front() == "main") return "rx_user_main";
    if(path.size() == 1 && (path.front() == "malloc" || path.front() == "realloc"))
        return "rx.user." + path.front();

    std::string name = path.front();
    for(size_t i = 1; i < path.size(); ++i) {
        name += '.';
        name += path[i];
    }
    return name;
}

std::string llvmType(const std::shared_ptr<IRBaseType>& type) {
    if(!type) throw std::runtime_error("IR value has no type");
    switch(type->type) {
        case IRBaseType::I1: return "i1";
        case IRBaseType::I8: return "i8";
        case IRBaseType::I32: return "i32";
        case IRBaseType::Ptr: return "ptr";
        case IRBaseType::Vec: return "%rx.vec";
        case IRBaseType::Void: return "void";
        case IRBaseType::Struct:
            return "%struct." + static_cast<const IRStructType&>(*type).name;
        case IRBaseType::Array: {
            const auto& array = static_cast<const IRArrayType&>(*type);
            return "[" + std::to_string(array.length) + " x " + llvmType(array.element) + "]";
        }
    }
    throw std::runtime_error("unknown IR type");
}

std::string llvmAddress(const IRAddress& address) {
    return (address.kind == IRAddress::Slot ? "%p" : "%v") + std::to_string(address.id);
}

std::string llvmValue(const IRValue& value) {
    if(value.is_symbol) return "%v" + std::to_string(value.symbol_id);
    if(value.size_of)
        return "ptrtoint (ptr getelementptr (" + llvmType(value.size_of) + ", ptr null, i32 1) to i32)";
    if(value.is_imm && value.type->type == IRBaseType::Ptr) return "null";
    if(value.is_imm) return std::to_string(static_cast<int32_t>(value.imm));
    if(value.is_ptr) throw std::runtime_error("unloaded pointer used as an LLVM value");
    if(value.address) return llvmAddress(*value.address);
    throw std::runtime_error("IR value was not lowered");
}

std::string llvmOp(IRInstruction::OpType op) {
    switch(op) {
        case IRInstruction::Add: return "add";
        case IRInstruction::Sub: return "sub";
        case IRInstruction::Mul: return "mul";
        case IRInstruction::Sdiv: return "sdiv";
        case IRInstruction::Udiv: return "udiv";
        case IRInstruction::Srem: return "srem";
        case IRInstruction::Urem: return "urem";
        case IRInstruction::And: return "and";
        case IRInstruction::Or: return "or";
        case IRInstruction::Xor: return "xor";
        case IRInstruction::Shl: return "shl";
        case IRInstruction::Lshr: return "lshr";
        case IRInstruction::Ashr: return "ashr";
        default: throw std::runtime_error("unsupported arithmetic IR instruction");
    }
}

std::string llvmPredicate(CompareInstruction::CompareType kind) {
    switch(kind) {
        case CompareInstruction::Eq: return "eq";
        case CompareInstruction::Neq: return "ne";
        case CompareInstruction::Slt: return "slt";
        case CompareInstruction::Sle: return "sle";
        case CompareInstruction::Sgt: return "sgt";
        case CompareInstruction::Sge: return "sge";
        case CompareInstruction::Ult: return "ult";
        case CompareInstruction::Ule: return "ule";
        case CompareInstruction::Ugt: return "ugt";
        case CompareInstruction::Uge: return "uge";
    }
    throw std::runtime_error("unknown comparison predicate");
}

} // namespace

void IRBuilder::PrintIR(std::ostream& out) const {
    // REIMU supplies printf/scanf as libc calls; these wrappers implement Rx core I/O.
    out << "target triple = \"riscv32-unknown-none-elf\"\n\n"
        << "@.rx.fmt.int = private constant [3 x i8] c\"%d\\00\"\n"
        << "@.rx.fmt.line = private constant [4 x i8] c\"%d\\0A\\00\"\n"
        << "declare i32 @printf(ptr, ...)\n"
        << "declare i32 @scanf(ptr, ...)\n"
        << "declare ptr @malloc(i32)\n"
        << "declare ptr @realloc(ptr, i32)\n\n"
        << "%rx.vec = type { ptr, i32, i32 }\n\n"
        << "define i32 @get_i32() {\nentry:\n"
        << "  %slot = alloca i32\n"
        << "  store i32 0, ptr %slot\n"
        << "  %count = call i32 (ptr, ...) @scanf(ptr @.rx.fmt.int, ptr %slot)\n"
        << "  %value = load i32, ptr %slot\n"
        << "  ret i32 %value\n}\n\n"
        << "define void @print_i32(i32 %value) {\nentry:\n"
        << "  %ignored = call i32 (ptr, ...) @printf(ptr @.rx.fmt.int, i32 %value)\n"
        << "  ret void\n}\n\n"
        << "define void @println_i32(i32 %value) {\nentry:\n"
        << "  %ignored = call i32 (ptr, ...) @printf(ptr @.rx.fmt.line, i32 %value)\n"
        << "  ret void\n}\n\n";

    std::vector<std::string> struct_names;
    for(const auto& entry : structs) struct_names.push_back(entry.first);
    std::sort(struct_names.begin(), struct_names.end());
    for(const auto& name : struct_names) {
        out << "%struct." << name << " = type { ";
        const auto& fields = structs.at(name)->fields;
        for(size_t i = 0; i < fields.size(); ++i) {
            if(i) out << ", ";
            out << llvmType(fields[i]);
        }
        out << " }\n";
    }
    if(!struct_names.empty()) out << '\n';

    for(const auto& [path, function_ptr] : functions) {
        if(path.size() == 1 &&
           (path.front() == "get_i32" || path.front() == "print_i32" || path.front() == "println_i32"))
            continue;
        const auto& function = *function_ptr;
        const std::string return_type = llvmType(function.return_type);
        out << "define " << return_type << " @" << llvmFunctionName(path) << '(';
        std::vector<SymbolID> params;
        for(const auto& param : function.params) params.push_back(param.first);
        std::sort(params.begin(), params.end());
        for(size_t i = 0; i < params.size(); ++i) {
            if(i) out << ", ";
            out << llvmType(function.params.at(params[i])) << " %v" << params[i];
        }
        out << ") {\n";
        if(function.basic_blocks.find(0) == function.basic_blocks.end())
            throw std::runtime_error("function has no entry block");
        std::vector<BlockID> block_ids;
        for(const auto& entry : function.basic_blocks) block_ids.push_back(entry.first);
        // The builder stores the entry under key 0, even when its label differs.
        std::sort(block_ids.begin(), block_ids.end());

        // Some operands still refer to a storage address. Materialize the value at
        // the instruction that uses it, within the same short-circuit path.
        std::size_t load_id = 0;
        auto printOperand = [&](const IRValue& value) {
            if(!value.is_ptr) return llvmValue(value);
            const auto name = "%emit.load." + std::to_string(load_id++);
            out << "  " << name << " = load " << llvmType(value.type)
                << ", ptr " << llvmAddress(*value.address) << '\n';
            return name;
        };

        for(BlockID key : block_ids) {
            const auto& block = function.basic_blocks.at(key);
            out << "b" << block->id << ":\n";
            if(block->instructions.empty())
                throw std::runtime_error("basic block has no terminator");
            const auto terminator = block->instructions.back()->op;
            if(terminator != IRInstruction::Ret && terminator != IRInstruction::Br &&
               terminator != IRInstruction::CondBr)
                throw std::runtime_error("basic block has no terminator");
            for(const auto& inst : block->instructions) {
                switch(inst->op) {
                    case IRInstruction::Alloca: {
                        const auto& item = static_cast<const AllocateInstruction&>(*inst);
                        out << "  %p" << item.id << " = alloca " << llvmType(item.type) << '\n';
                        break;
                    }
                    case IRInstruction::Store: {
                        const auto& item = static_cast<const StoreInstruction&>(*inst);
                        const auto operand = printOperand(item.value);
                        out << "  store " << llvmType(item.value.type) << ' ' << operand
                            << ", ptr " << llvmAddress(item.address) << '\n';
                        break;
                    }
                    case IRInstruction::Load: {
                        const auto& item = static_cast<const LoadInstruction&>(*inst);
                        out << "  %v" << item.symbol_id << " = load " << llvmType(item.value_type)
                            << ", ptr " << llvmAddress(item.address) << '\n';
                        break;
                    }
                    case IRInstruction::Getelementptr: {
                        const auto& item = static_cast<const GetElementPointerInstruction&>(*inst);
                        out << "  %p" << item.target << " = getelementptr " << llvmType(item.type)
                            << ", ptr " << llvmAddress(item.start);
                        for(const auto& index : item.index)
                            out << ", " << llvmType(index.type) << ' ' << llvmValue(index);
                        out << '\n';
                        break;
                    }
                    case IRInstruction::ZExt: {
                        const auto& item = static_cast<const ZeroExtendInstruction&>(*inst);
                        out << "  %v" << item.id << " = zext i1 "
                            << llvmValue(item.value) << " to i32\n";
                        break;
                    }
                    case IRInstruction::ICmp: {
                        const auto& item = static_cast<const CompareInstruction&>(*inst);
                        out << "  %v" << item.id << " = icmp " << llvmPredicate(item.cmp_type)
                            << ' ' << llvmType(item.type) << ' ' << llvmValue(item.left)
                            << ", " << llvmValue(item.right) << '\n';
                        break;
                    }
                    case IRInstruction::Call: {
                        const auto& item = static_cast<const CallInstruction&>(*inst);
                        const std::string type = llvmType(item.return_type);
                        if(type != "void") out << "  %v" << item.id << " = ";
                        else out << "  ";
                        const auto name = item.is_external ? item.name.front() : llvmFunctionName(item.name);
                        out << "call " << type << " @" << name << '(';
                        for(size_t i = 0; i < item.params.size(); ++i) {
                            if(i) out << ", ";
                            out << llvmType(item.params[i].type) << ' ' << llvmValue(item.params[i]);
                        }
                        out << ")\n";
                        break;
                    }
                    case IRInstruction::Br: {
                        const auto& item = static_cast<const BranchInstruction&>(*inst);
                        out << "  br label %b" << item.next_block << '\n';
                        break;
                    }
                    case IRInstruction::CondBr: {
                        const auto& item = static_cast<const ConditionBranchInstruction&>(*inst);
                        if(!item.cond.type || item.cond.type->type != IRBaseType::I1)
                            throw std::runtime_error("conditional branch requires an i1 operand");
                        const auto cond = printOperand(item.cond);
                        out << "  br i1 " << cond << ", label %b" << item.true_block
                            << ", label %b" << item.false_block << '\n';
                        break;
                    }
                    case IRInstruction::Ret: {
                        const auto& item = static_cast<const ReturnInstruction&>(*inst);
                        if(return_type == "void") out << "  ret void\n";
                        else out << "  ret " << return_type << ' ' << llvmValue(item.return_value) << '\n';
                        break;
                    }
                    default: {
                        const std::string op = llvmOp(inst->op);
                        const auto& item = static_cast<const ArithmeticInstruction&>(*inst);
                        out << "  %v" << item.id << " = " << op << ' '
                            << llvmType(item.type) << ' ' << llvmValue(item.left)
                            << ", " << llvmValue(item.right) << '\n';
                        break;
                    }
                }
            }
        }
        out << "}\n\n";
    }
    out << "define i32 @main() {\nentry:\n"
        << "  call void @" << llvmFunctionName({"main"}) << "()\n"
        << "  ret i32 0\n}\n";
}
