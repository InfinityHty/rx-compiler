#pragma once
#include <optional>
#include"IRType.h"
using SymbolID = uint32_t; // 赋值符号
using SlotID = uint32_t; // 内存位置
using BlockID = uint32_t; // 基本块编号
struct IRAddress{
    enum Kind{Slot,Symbol};
    Kind kind = Slot;
    uint32_t id = 0;
};
class IRValue{
public:
    std::shared_ptr<IRBaseType> type;
    // 如果是立即数，不需要额外分配名字
    bool is_imm = false;
    uint32_t imm;
    // %v0 Symbol
    bool is_symbol = false;
    SymbolID symbol_id;
    // 地址可作为可读写位置，也可作为引用值。
    bool is_ptr = false;
    std::optional<IRAddress> address;
    std::shared_ptr<IRBaseType> size_of;
};
// Instruction基类
class IRInstruction{
public:
    enum OpType{Add,Sub,Mul,Sdiv,Udiv,Srem,Urem,And,Or,Xor,Shl,Lshr,Ashr,ICmp,ZExt,
    Alloca,Load,Store,Getelementptr,Br,CondBr,Ret,Call,Unknown};
    OpType op;
    IRInstruction(OpType op) : op(op){}
};
class ArithmeticInstruction : public IRInstruction{
public:
    // add i32 %a, %b
    std::shared_ptr<IRBaseType> type; // 操作数类型
    IRValue left,right; // 两个操作数
    SymbolID id;
    ArithmeticInstruction(OpType op) : IRInstruction(op){}
};
class CompareInstruction : public IRInstruction{
public:
    // %cmp = icmp eq i32 %a, %b
    std::shared_ptr<IRBaseType> type;
    IRValue left,right;
    SymbolID id;
    enum CompareType{Eq,Neq,Slt,Sle,Sgt,Sge,Ult,Ule,Ugt,Uge};
    CompareType cmp_type;
    CompareInstruction(OpType op) : IRInstruction(op){} 
};
class ZeroExtendInstruction : public IRInstruction{
public:
    IRValue value;
    SymbolID id;
    ZeroExtendInstruction() : IRInstruction(ZExt){}
};
class AllocateInstruction : public IRInstruction{
public:
    // %p = alloca i32
    std::shared_ptr<IRBaseType> type;
    SlotID id;
    AllocateInstruction(OpType op) : IRInstruction(op){} 
};
class StoreInstruction : public IRInstruction{
public:
    // store i32 42, ptr %p
    IRValue value;
    IRAddress address;
    StoreInstruction(OpType op) : IRInstruction(op){}
};
class LoadInstruction : public IRInstruction{
public:
    // %x = load i32, ptr %p
    std::shared_ptr<IRBaseType> value_type;
    IRAddress address;
    SymbolID symbol_id;
    LoadInstruction(OpType op) : IRInstruction(op){}
};
class BranchInstruction : public IRInstruction{
public:
    BlockID next_block;
    BranchInstruction(OpType op) : IRInstruction(op){}
};
class ConditionBranchInstruction : public IRInstruction{
public:
    IRValue cond;
    BlockID true_block,false_block;
    ConditionBranchInstruction(OpType op) : IRInstruction(op){}
};
class ReturnInstruction : public IRInstruction{
public:
    IRValue return_value;
    ReturnInstruction(OpType op) : IRInstruction(op){}
};
class CallInstruction : public IRInstruction{
public:
    std::vector<std::string> name;
    std::vector<IRValue> params;
    std::shared_ptr<IRBaseType> return_type;
    bool is_external = false;
    SymbolID id = 0;
    CallInstruction(OpType op) : IRInstruction(op){}
};
class GetElementPointerInstruction : public IRInstruction{
public:
    std::shared_ptr<IRBaseType> type;
    IRAddress start;
    SlotID target;
    std::vector<IRValue> index; // 第一个index表示相对本体的位移，第二个为在本体中第几个，如果有嵌套以此类推
    GetElementPointerInstruction(OpType op) : IRInstruction(op){}
};
