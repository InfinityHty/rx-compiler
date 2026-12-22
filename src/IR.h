#pragma once
#include<memory> // 改用智能指针，防止内存泄漏
#include<string>
#include<vector>
#include<unordered_set>
#include<ostream>
#include<functional>
#include "Semantic.h"
#include"IRType.h"
#include"IRInstruction.h"
class Codegen;
using SymbolPath = std::vector<std::string>;
class IRBuilder{
public:
    void BuildIR(CrateNode* node,SemanticResult &result);
    void PrintIR(std::ostream& out) const; // 输出 LLVM IR 文本
private:
    friend Codegen;
    struct IRBasicBlock;
    struct IRFunction;
    struct IRFunction{
        // 每个函数内parameter，blockid和SSA assign id不重复
        std::shared_ptr<IRBaseType> return_type;
        std::unordered_map<SymbolID,std::shared_ptr<IRBaseType>> params; // symbol_id到类型映射
        std::unordered_map<BlockID,std::shared_ptr<IRBasicBlock>> basic_blocks{}; // block存储时不需要按照序关系
        // 默认编号为0的是entry block
    };
    std::map<SymbolPath,std::shared_ptr<IRFunction>> functions; // 每一项都指向一个函数
    struct IRStruct{ 
        std::vector<std::shared_ptr<IRBaseType>> fields; // 只需记录顺序和类型
        // 在 LLVM IR 中，结构体只需要保存它的数据布局
    };
    std::unordered_map<std::string,std::shared_ptr<IRStruct>> structs;
    struct IRConstant{
        std::shared_ptr<IRBaseType> type;
        long long value;
    };
    std::map<SymbolPath,std::shared_ptr<IRConstant>> constants; // 包括了struct里的关联常量
    struct IRBasicBlock{
        BlockID id;
        std::vector<std::shared_ptr<IRInstruction>> instructions;
        // std::shared_ptr<IRBasicBlock> true_target,false_target; // 至多两个后继
    };
    struct LoopContext{
        BlockID header;
        std::shared_ptr<IRBasicBlock> exit;
        IRValue result_slot;
    };
    std::vector<LoopContext> loop_stack;

    // Tools
    std::shared_ptr<IRBaseType> GetIRType(SemanticCheck::TypeInfo type,SemanticResult& result);
    void BuildBasicBlocks(FnItemNode* node,const SemanticCheck::FunctionInfo& signature,SemanticResult &result);
    IRValue BuildInstructions(ASTNode* node,SemanticResult &result);
    void EnterFunctionInit();
    std::shared_ptr<IRBasicBlock> NewBlock(); // 生成一个新block
    bool BlockTerminated() const; // 前面的语句已经存在了ret或者分支跳转，不需要继续lower后面的
    void EmitAlloca(const std::shared_ptr<AllocateInstruction>& inst); // 决定这个alloca指令放在哪个块，其中包含了memory的写入
    IRValue AllocateSlot(std::shared_ptr<IRBaseType> type, SemanticResult& result);
    IRValue AllocateResultSlot(ASTNode* node,SemanticResult &result); // alloca一个slot，后续用来存放结果
    void StoreResult(IRValue value, const IRValue& slot); // 把值存进slot
    IRValue LoadLocalValue(IRValue value); // 从slot中load值，返回symbol
    void EmitBranch(BlockID target); // 生成Br指令，指向target
    IRValue Dereference(IRValue value); // 解引用一层
    IRValue CoerceReference(IRValue value, const SemanticCheck::TypeInfo& actual,
                            const SemanticCheck::TypeInfo& expected, SemanticResult& result);
    IRValue Materialize(IRValue value, SemanticResult& result);
    IRValue Project(IRValue base, std::vector<IRValue> indices,
                    std::shared_ptr<IRBaseType> type, SemanticResult& result);
    IRValue EmitArithmetic(IRInstruction::OpType op, IRValue left, IRValue right);
    IRValue EmitCompare(CompareInstruction::CompareType predicate, IRValue left, IRValue right);
    IRValue EmitCall(SymbolPath path, std::shared_ptr<IRBaseType> type,
                     std::vector<IRValue> params, bool is_external = false);
    void EmitCondition(IRValue condition, BlockID when_true, BlockID when_false);
    void ForEachElement(IRValue length, SemanticResult& result, const std::function<void(IRValue)>& body);
    IRValue NewBox(IRValue contents, std::shared_ptr<IRBaseType> box_type);
    IRValue VecField(IRValue vec, unsigned field, SemanticResult& result);
    IRValue VecElement(IRValue vec, IRValue index, SemanticResult& result);
    IRValue NewVec(std::shared_ptr<IRBaseType> type, SemanticResult& result);
    void PushVec(IRValue vec, IRValue value, SemanticResult& result);
    std::shared_ptr<IRFunction> GetValueHelper(const SymbolPath& path,
        const SemanticCheck::TypeInfo& type, SemanticResult& result, bool compare);
    IRValue CloneValue(const SemanticCheck::TypeInfo& type, IRValue value, SemanticResult& result);
    IRValue EqualValue(const SemanticCheck::TypeInfo& type, IRValue left, IRValue right, SemanticResult& result);
    IRValue CloneContents(const SemanticCheck::TypeInfo& type, IRValue value, SemanticResult& result);
    IRValue EqualContents(const SemanticCheck::TypeInfo& type, IRValue left, IRValue right, SemanticResult& result);
    long long GetConstValue(SemanticCheck::ConstantInfo& info,SemanticResult& result);
    // memory
    std::unordered_map<SlotID,std::shared_ptr<IRBaseType>> memory; // 记录函数内被分配的内存的type
    // path
    std::vector<std::unordered_map<std::string,SlotID>> scopes; // 变量作用域维护
    std::unordered_map<std::string,SymbolID> top_params; // 函数传入参数
    int layer = 0; // 层次
    uint32_t symbol_id_counter = 0; // block编号和symbol编号共用同一套系统
    std::shared_ptr<IRBasicBlock> cur_block; // 记录当前block
    std::shared_ptr<IRFunction> cur_function; // 记录当前function名
    std::string current_impl_type;
    bool require_complete = true;

};
