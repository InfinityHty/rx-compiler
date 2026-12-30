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
        case AssemblyBaseInstruction::Mul: return "mul";
        case AssemblyBaseInstruction::Div: return "div";
        case AssemblyBaseInstruction::Divu: return "divu";
        case AssemblyBaseInstruction::Rem: return "rem";
        case AssemblyBaseInstruction::Remu: return "remu";
        case AssemblyBaseInstruction::Li: return "li";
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
        case AssemblyBaseInstruction::J: return "j";
        case AssemblyBaseInstruction::Ret: return "ret";
        case AssemblyBaseInstruction::Call: return "call";
        case AssemblyBaseInstruction::Tail: return "tail";
        default: return "";
    }
}
void ArithmeticAssemblyInstruction::PrintInstruction(std::ostream &out){
    out << "  " << PrintOpTypeName(op) << " " << PrintRegName(rd) << ", ";
    switch(op){
        case Add: case Sub: case And: case Or: case Xor: case Sll: case Srl: case Sra:
        case Slt: case Sltu: case Mul: case Div: case Divu: case Rem: case Remu:
            out << PrintRegName(rs1) << ", " << PrintRegName(rs2) << '\n';
            break;
        case Li:
            out << static_cast<int32_t>(imm) << '\n';
            break;
        default:
            out << PrintRegName(rs1) << ", " << static_cast<int32_t>(imm) << '\n';
            break;
    }
}
void MemoryAssemblyInstruction::PrintInstruction(std::ostream &out){
    const auto reg = (op == Sb || op == Sh || op == Sw) ? rs2 : rd;
    out << "  " << PrintOpTypeName(op) << " " << PrintRegName(reg) << ", "
        << static_cast<int32_t>(imm) << "(" << PrintRegName(rs1) << ")\n";
}
void ControlAssemblyInstruction::PrintInstruction(std::ostream &out){
    if(op == Label){
        out << label << ":\n";
        return;
    }
    out << "  " << PrintOpTypeName(op);
    switch(op){
        case Beq: case Bge: case Bgeu: case Blt: case Bltu: case Bne:
            out << " " << PrintRegName(rs1) << ", " << PrintRegName(rs2) << ", " << label;
            break;
        case Jal:
            out << " " << PrintRegName(rd) << ", " << label;
            break;
        case Jalr:
            out << " " << PrintRegName(rd) << ", " << static_cast<int32_t>(imm) << "(" << PrintRegName(rs1) << ")";
            break;
        case J: case Call: case Tail:
            out << " " << label;
            break;
        default:
            break;
    }
    out << '\n';
}
