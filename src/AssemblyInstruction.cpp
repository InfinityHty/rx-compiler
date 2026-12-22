#include "AssemblyInstruction.h"
// 32个寄存器转string
std::string AssemblyBaseInstruction::PrintRegName(RegName name){
    switch(name){
        case zero: return "zero";
        case ra: return "ra";
        case sp: return "sp";
        case gp: return "gp";
        case tp: return "tp";
        case t0: return "t0";
        case t1: return "t1";
        case t2: return "t2";
        case s0: return "s0";
        case s1: return "s1";
        case a0: return "a0";
        case a1: return "a1";
        case a2: return "a2";
        case a3: return "a3";
        case a4: return "a4";
        case a5: return "a5";
        case a6: return "a6";
        case a7: return "a7";
        case s2: return "s2";
        case s3: return "s3";
        case s4: return "s4";
        case s5: return "s5";
        case s6: return "s6";
        case s7: return "s7";
        case s8: return "s8";
        case s9: return "s9";
        case s10: return "s10";
        case s11: return "s11";
        case t3: return "t3";
        case t4: return "t4";
        case t5: return "t5";
        case t6: return "t6";
        default: return "";
    }
}
std::string AssemblyBaseInstruction::PrintOpTypeName(AssemblyBaseInstruction::OpType op){
    switch(op){
        // Arithmetic
        case AssemblyBaseInstruction::Add: return "add";
        case AssemblyBaseInstruction::Sub: return "sub";
        case AssemblyBaseInstruction::And: return "and";
        case AssemblyBaseInstruction::Or: return "or";
        case AssemblyBaseInstruction::Xor: return "xor";
        case AssemblyBaseInstruction::Sll: return "sll";
        case AssemblyBaseInstruction::Srl: return "srl";
        case AssemblyBaseInstruction::Sra: return "sra";
        case AssemblyBaseInstruction::Slt: return "slt";
        case AssemblyBaseInstruction::Sltu: return "sltu";
        case AssemblyBaseInstruction::Addi: return "addi";
        case AssemblyBaseInstruction::Andi: return "andi";
        case AssemblyBaseInstruction::Ori: return "ori";
        case AssemblyBaseInstruction::Xori: return "xori";
        case AssemblyBaseInstruction::Slli: return "slli";
        case AssemblyBaseInstruction::Srli: return "srli";
        case AssemblyBaseInstruction::Srai: return "srai";
        case AssemblyBaseInstruction::Slti: return "slti";
        case AssemblyBaseInstruction::Sltiu: return "sltiu";
        // Memory
        case AssemblyBaseInstruction::Lb: return "lb";
        case AssemblyBaseInstruction::Lbu: return "lbu";
        case AssemblyBaseInstruction::Lh: return "lh";
        case AssemblyBaseInstruction::Lhu: return "lhu";
        case AssemblyBaseInstruction::Lw: return "lw";
        case AssemblyBaseInstruction::Sb: return "sb";
        case AssemblyBaseInstruction::Sh: return "sh";
        case AssemblyBaseInstruction::Sw: return "sw";
        // Control
        case AssemblyBaseInstruction::Beq: return "beq";
        case AssemblyBaseInstruction::Bge: return "bge";
        case AssemblyBaseInstruction::Bgeu: return "bgeu";
        case AssemblyBaseInstruction::Blt: return "blt";
        case AssemblyBaseInstruction::Bltu: return "bltu";
        case AssemblyBaseInstruction::Bne: return "bne";
        case AssemblyBaseInstruction::Jal: return "jal";
        case AssemblyBaseInstruction::Jalr: return "jalr";
        case AssemblyBaseInstruction::Auipc: return "auipc";
        case AssemblyBaseInstruction::Lui: return "lui";
        default: return "";
    }
}
void ArithmeticAssemblyInstruction::PrintInstruction(std::ostream &out){
    if(op == Add || op == Sub || op == And || op == Or || op == Xor || op == Sll || op == Srl || op == Sra || op == Slt || op == Sltu){
        out << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", " << PrintRegName(rs1) << ", " << PrintRegName(rs2) << '\n';
    }
    else{
        out << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", " << PrintRegName(rs1) << ", " << imm << '\n';
    }
}
void MemoryAssemblyInstruction::PrintInstruction(std::ostream &out){
    if(op == Lb || op == Lbu || op == Lh || op == Lhu || op == Lw){
        out << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", " << imm << "(" << PrintRegName(rs1) << ")\n";
    }
    else{
        out << PrintOpTypeName(op) << " " << PrintRegName(rs2) << ", " << imm << "(" << PrintRegName(rs1) << ")\n";
    }
}
void ControlAssemblyInstruction::PrintInstruction(std::ostream &out){
    if(op == Beq || op == Bge || op == Bgeu || op == Blt || op == Bltu || op == Bne){
        out << PrintOpTypeName(op) << " " << PrintRegName(rs1) << ", " << PrintRegName(rs2) << ", " << label << '\n';
    }
    else if(op == Jal){
        out << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", " << label << "\n";
    }
    else if(op == Jalr){
        out << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", " << PrintRegName(rs1) << ", " << imm << "\n";
    }
}
