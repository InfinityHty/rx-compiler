#pragma once
#include<memory> // 改用智能指针，防止内存泄漏
#include<string>
#include<vector>
#include<unordered_set>
#include<ostream>
#include "Semantic.h"
#include"IRType.h"
#include"IRInstruction.h"

class IRBuilder{
public:
    void BuildIR(CrateNode* node,SemanticResult &result, bool require_complete = false);
    void PrintIR(std::ostream& out) const; // 输出 LLVM IR 文本
private:
    struct IRBasicBlock;
    struct IRFunction;
    struct IRFunction{
        // 每个函数内parameter，blockid和SSA assign id不重复
        std::shared_ptr<IRBaseType> return_type;
        std::unordered_map<SymbolID,std::shared_ptr<IRBaseType>> params; // symbol_id到类型映射
        std::unordered_map<BlockID,std::shared_ptr<IRBasicBlock>> basic_blocks{}; // block存储时不需要按照序关系
        // 默认编号为0的是entry block
    };
    std::unordered_map<std::string,std::shared_ptr<IRFunction>> functions; // 每一项都指向一个函数
    struct IRStruct{
        std::vector<std::shared_ptr<IRBaseType>> fields; // 只需记录顺序和类型
    };
    std::unordered_map<std::string,std::shared_ptr<IRStruct>> structs;
    std::unordered_map<std::string,std::shared_ptr<IRBaseType>> constants;
    struct IRBasicBlock{
        BlockID id;
        std::vector<std::shared_ptr<IRInstruction>> instructions;
        std::shared_ptr<IRBasicBlock> true_target,false_target; // 至多两个后继
    };

    // Tools
    std::shared_ptr<IRBaseType> GetIRType(SemanticCheck::TypeInfo type,SemanticResult& result);
    void BuildBasicBlocks(FnItemNode* node,SemanticResult &result);
    IRValue BuildInstructions(ASTNode* node,SemanticResult &result);

    std::unordered_map<SlotID,std::shared_ptr<IRBaseType>> memory; // 记录函数内被分配的内存的type
    // path
    std::vector<std::unordered_map<std::string,SlotID>> scopes; // 变量作用域维护
    std::unordered_map<std::string,SymbolID> top_params; // 函数传入参数
    int layer = 0;
    uint32_t symbol_id_counter = 0; // block编号和symbol编号共用同一套系统
    std::shared_ptr<IRBasicBlock> cur_block; // 记录当前block
    std::shared_ptr<IRFunction> cur_function; // 记录当前function名
    bool require_complete = false;

};
