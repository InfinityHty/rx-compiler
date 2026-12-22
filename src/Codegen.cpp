#include "Codegen.h"
#include "AssemblyInstruction.h"
void Codegen::BuildAssemblyCode(IRBuilder &ir){
    for(auto ir_function: ir.functions){
        auto as_function = std::make_shared<AssemblyFunction>();
        functions[EncodeLabel(ir_function.first,-1)] = as_function; // 登记函数
        // 统计整个function要分配多少栈内存
        as_function->prologue = BuildPrologue();
        for(auto ir_block: ir_function.second->basic_blocks){
            auto as_block = std::make_shared<AssemblyBlock>();
            as_function->blocks[EncodeLabel(ir_function.first,ir_block.first)] = as_block;
            // 规定如果block里存在return语句，就把返回值load到a0中，然后跳转到统一的return_block
            for(auto ir_instruction: ir_block.second->instructions){
                as_block->instructions.push_back(BuildInstruction(ir_instruction));
            }
        }
        as_function->epilogue = BuildEpilogue();
    }
}
void Codegen::PrintAssemblyCode(std::ostream &out){

}
// Tools
std::string Codegen::IntToString(BlockID id){
    std::string ans{};
    if(id == 0) return "0";
    while(id != 0){
        ans = char(id % 10 + '0') + ans;
        id /= 10;
    }
    return ans;
}
std::string Codegen::EncodeLabel(std::vector<std::string> func_name,BlockID id){
    std::string label{};
    for(auto segment: func_name){
        label = label + segment + "_";
    }
    // 规定如果id=-1 则为函数label，id≥0，则为函数里的block label
    if(id >= 0){
        label = label + "block" + IntToString(id);
    }
    return label;
}
std::shared_ptr<Codegen::AssemblyBlock> Codegen::BuildPrologue(){

}
std::shared_ptr<Codegen::AssemblyBlock> Codegen::BuildEpilogue(){

}
std::shared_ptr<AssemblyBaseInstruction> Codegen::BuildInstruction(std::shared_ptr<IRInstruction> ir_ins){
    
}