#pragma once
#include "AssemblyInstruction.h"
#include "IR.h"
#include <memory>
#include <vector>
#include <unordered_map>
class Codegen{
public:
    void BuildAssemblyCode(IRBuilder &ir);
    void PrintAssemblyCode(std::ostream &out);
private:
    struct AssemblyBlock;
    struct AssemblyFunction{
        uint32_t stack_size = 0; // 给这个函数分配的栈内存大小（16B的整数倍）
        // 不管这个函数里面有没有调用，都在一开始把ra存储在栈底
        std::shared_ptr<AssemblyBlock> prologue; // 进入一个函数前的准备工作（1.分配栈帧 2.把返回地址放进栈底 3.给参数分配寄存器/栈内存）
        std::unordered_map<std::string,std::shared_ptr<AssemblyBlock>> blocks; // 命名规范：函数名_块名
        std::shared_ptr<AssemblyBlock> epilogue; // 退出函数时的收尾工作（收回栈帧，从ra中取出返回地址，ret）
    };
    struct AssemblyBlock{
        // 指令有顺序for
        std::vector<std::shared_ptr<AssemblyBaseInstruction>> instructions;
    };
    std::unordered_map<std::string,std::shared_ptr<AssemblyFunction>> functions;
    std::shared_ptr<AssemblyFunction> cur_function;
    // 维护寄存器分配映射，栈内存分配映射情况
    uint32_t cur_stack_size = 0;
    // Tools
    std::string EncodeLabel(std::vector<std::string> func_name,BlockID id);
    std::shared_ptr<AssemblyBlock> BuildPrologue(); // 函数序言
    std::shared_ptr<AssemblyBlock> BuildEpilogue(); // 函数尾声
    std::shared_ptr<AssemblyBaseInstruction> BuildInstruction(std::shared_ptr<IRInstruction> ir_ins);
    std::string IntToString(BlockID id);
};
// All-stack