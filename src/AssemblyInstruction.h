#pragma once
#include <cinttypes>
#include <string>
#include <ostream>
enum RegName{zero,ra,sp,gp,tp,t0,t1,t2,s0,s1,a0,a1,a2,a3,
    a4,a5,a6,a7,s2,s3,s4,s5,s6,s7,s8,s9,s10,s11,t3,t4,t5,t6};
class AssemblyBaseInstruction{
public:
    enum OpType{Add,Sub,And,Or,Xor,Sll,Srl,Sra,Slt,Sltu,
        Addi,Andi,Ori,Xori,Slli,Srli,Srai,Slti,Sltiu,
        Lb,Lbu,Lh,Lhu,Lw,Sb,Sh,Sw,
        Beq,Bge,Bgeu,Blt,Bltu,Bne,Jal,Jalr,Auipc,Lui,J,Ret,
        Mul,Div,Divu,Rem,Remu,Li,Call,Tail,Label};

    AssemblyBaseInstruction();
    AssemblyBaseInstruction(OpType op_, RegName rd_ = zero, RegName rs1_ = zero, RegName rs2_ = zero, uint32_t imm_ = 0) : op(op_), rd(rd_), rs1(rs1_), rs2(rs2_), imm(imm_){}
    OpType op;
    RegName rd,rs1,rs2;
    uint32_t imm;
    virtual void PrintInstruction(std::ostream &out) = 0;
protected:
    std::string PrintRegName(RegName name);
    std::string PrintOpTypeName(OpType op);
};
class ArithmeticAssemblyInstruction : public AssemblyBaseInstruction{
public:
    ArithmeticAssemblyInstruction();
    ArithmeticAssemblyInstruction(OpType op_, RegName rd_ = zero, RegName rs1_ = zero, RegName rs2_ = zero, uint32_t imm_ = 0) : AssemblyBaseInstruction(op_,rd_,rs1_,rs2_,imm_){}
    void PrintInstruction(std::ostream &out) override;
};
class MemoryAssemblyInstruction : public AssemblyBaseInstruction{
public:
    MemoryAssemblyInstruction();
    MemoryAssemblyInstruction(OpType op_, RegName rd_ = zero, RegName rs1_ = zero, RegName rs2_ = zero, uint32_t imm_ = 0) : AssemblyBaseInstruction(op_,rd_,rs1_,rs2_,imm_){}
    void PrintInstruction(std::ostream &out) override;
};
class ControlAssemblyInstruction : public AssemblyBaseInstruction{
public:
    std::string label; // 要跳转到的block label
    ControlAssemblyInstruction();
    ControlAssemblyInstruction(OpType op_, RegName rd_ = zero, RegName rs1_ = zero, RegName rs2_ = zero, uint32_t imm_ = 0,std::string label_ = "") : AssemblyBaseInstruction(op_,rd_,rs1_,rs2_,imm_){
        label = label_;
    }
    void PrintInstruction(std::ostream &out) override;
};
