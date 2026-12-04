#include "IR.h"
#include "AST.h"
#include "IRInstruction.h"
#include "IRType.h"
#include <algorithm>
#include <memory>
#include <stdexcept>
// 类型定义（Type Definitions）：主要是 struct 类型
// 全局变量与常量（Global Variables / Constants）
// 函数声明（Function Declarations）：包括外部函数
// 函数定义（Function Definitions）：包含具体 BasicBlock 和 Instruction
void IRBuilder::BuildIR(CrateNode* node,SemanticResult& result){
    // 构建所有函数块
    for(auto func : result.functions_table){
        auto ir_func = std::make_shared<IRFunction>();
        ir_func->return_type = GetIRType(*func.second.return_type,result);
        std::vector<std::string> func_name{};
        func_name.push_back(func.first);
        functions[func_name] = ir_func;
    }
    // 构建所有常量
    for(auto constant : result.constants_table){
        std::vector<std::string> const_name;
        const_name.push_back(constant.first);
        constants[const_name] = GetIRType(*constant.second.type,result);
    }
    // 构建所有结构体
    for(auto struc : result.structs_table){
        auto ir_struct = std::make_shared<IRStruct>();
        for(auto field_name : struc.second.field_order){
            ir_struct->fields.push_back(GetIRType(*struc.second.fields[field_name],result));
        }
        // 结构体携带的常量
        for(auto constant: struc.second.consts){
            std::vector<std::string> const_name{};
            const_name.push_back(struc.first);
            const_name.push_back(constant.first);
            constants[const_name] = GetIRType(*constant.second->type,result);
        }
        structs[struc.first] = ir_struct;
    }
    // 进入每个函数构建基本块
    for(auto item : node->items){
        if(item->kind == FnItem){
            auto func_node = static_cast<FnItemNode*>(item);
            EnterFunctionInit();
            std::vector<std::string> func_name;
            func_name.push_back(func_node->name);
            cur_function = functions[func_name]; // 全局函数名
            for(auto param : result.functions_table[func_node->name].params){
                cur_function->params[symbol_id_counter] = GetIRType(*param.second->type,result);
                top_params[param.first] = symbol_id_counter++; // 函数传入参数编号和临时变量同一个系统
            }
            BuildBasicBlocks(func_node,result);
        }
    }
}
// Tools
void IRBuilder::EnterFunctionInit(){
    scopes.clear();
    scopes.emplace_back();
    top_params.clear();
    memory.clear();
    loop_stack.clear();
    layer = 0;
    symbol_id_counter = 0;
}
std::shared_ptr<IRBaseType> IRBuilder::GetIRType(SemanticCheck::TypeInfo type,SemanticResult& result){
    // 基础的IR类型
    if(type.kind == SemanticCheck::TypeInfo::I32 || type.kind == SemanticCheck::TypeInfo::Default
    || type.kind == SemanticCheck::TypeInfo::U32
    || type.kind == SemanticCheck::TypeInfo::Isize || type.kind == SemanticCheck::TypeInfo::Usize){
        return std::make_shared<IRPrimaryType>(IRBaseType::I32);
    }
    if(type.kind == SemanticCheck::TypeInfo::Bool){
        return std::make_shared<IRPrimaryType>(IRBaseType::I1);
    }
    if(type.kind == SemanticCheck::TypeInfo::Ref || type.kind == SemanticCheck::TypeInfo::Box){
        auto ptr = std::make_shared<IRPointerType>(IRBaseType::Ptr);
        ptr->element = GetIRType(*type.element,result);
        return ptr;
    }
    if(type.kind == SemanticCheck::TypeInfo::Struct){
        auto ptr = std::make_shared<IRStructType>(IRBaseType::Struct);
        ptr->name = type.name;
        return ptr;
    }
    if(type.kind == SemanticCheck::TypeInfo::Array){
        auto ptr = std::make_shared<IRArrayType>(IRBaseType::Array);
        ptr->length = type.length;
        ptr->element = GetIRType(*type.element,result);
        return ptr;
    }
    return std::make_unique<IRBaseType>(IRBaseType::Void);
}
void IRBuilder::BuildBasicBlocks(FnItemNode* node,SemanticResult &result){
    cur_block = NewBlock();
    cur_function->basic_blocks[0] = cur_block;
    for(const auto& [name,param] : result.functions_table.at(node->name).params){
        if(!param->mut) continue;
        const auto symbol_id = top_params.at(name);
        auto alloc = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc->type = cur_function->params.at(symbol_id);
        alloc->id = result.ptr_id_counter++;
        EmitAlloca(alloc);

        IRValue value{};
        value.type = alloc->type;
        value.is_symbol = true;
        value.symbol_id = symbol_id;
        IRValue slot{};
        slot.type = alloc->type;
        slot.is_ptr = true;
        slot.address = IRAddress{IRAddress::Slot,alloc->id};
        StoreResult(value,slot);
        scopes[0][name] = alloc->id;
    }
    auto value = BuildInstructions(node->blockExpr,result);
    if(BlockTerminated()) return;
    auto ret = std::make_shared<ReturnInstruction>(IRInstruction::Ret);
    ret->return_value = LoadLocalValue(value);
    cur_block->instructions.push_back(ret); // 每个函数的返回值
}
bool IRBuilder::BlockTerminated() const{
    if(cur_block->instructions.empty()) return false;
    auto op = cur_block->instructions.back()->op;
    return op == IRInstruction::Ret || op == IRInstruction::Br || op == IRInstruction::CondBr;
}
std::shared_ptr<IRBuilder::IRBasicBlock> IRBuilder::NewBlock(){
    auto block = std::make_shared<IRBasicBlock>();
    block->id = symbol_id_counter++;
    return block;
}
void IRBuilder::EmitBranch(BlockID target){
    auto br = std::make_shared<BranchInstruction>(IRInstruction::Br);
    br->next_block = target;
    cur_block->instructions.push_back(br);
}
void IRBuilder::EmitAlloca(const std::shared_ptr<AllocateInstruction>& inst){
    memory[inst->id] = inst->type; // Allocate和存进memory绑定
    if(loop_stack.empty()){
        // 没有内部循环
        cur_block->instructions.push_back(inst);
    }
    else{
        auto& entry = cur_function->basic_blocks.at(0)->instructions;
        entry.insert(entry.begin(),inst);
        // 内部循环的栈槽放在entry block里分配，防止由于无限循环导致无限分配slot
    }
}
IRValue IRBuilder::AllocateResultSlot(ASTNode* node,SemanticResult &result){
    const auto& type = result.expressions_table.at(node);
    if(type.kind == SemanticCheck::TypeInfo::Unit || type.kind == SemanticCheck::TypeInfo::Never)
        return {};
    auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
    alloc_inst->type = GetIRType(type,result);
    if(alloc_inst->type->type == IRBaseType::Void) return {};
    alloc_inst->id = result.ptr_id_counter++;
    EmitAlloca(alloc_inst);
    IRValue slot{};
    slot.type = alloc_inst->type;
    slot.is_ptr = true;
    slot.address = IRAddress{IRAddress::Slot,alloc_inst->id};
    return slot;
}
void IRBuilder::StoreResult(IRValue value, const IRValue& slot){
    value = LoadLocalValue(value);
    auto store = std::make_shared<StoreInstruction>(IRInstruction::Store);
    store->value = value;
    store->address = *slot.address;
    cur_block->instructions.push_back(store);
}
IRValue IRBuilder::LoadLocalValue(IRValue value){
    if(value.is_ptr){
        if(value.type->type == IRBaseType::Void) return {};
        auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
        load->value_type = value.type;
        load->address = *value.address;
        load->symbol_id = symbol_id_counter++;
        cur_block->instructions.push_back(load);
        value.is_ptr = false;
        value.address.reset();
        value.is_symbol = true;
        value.symbol_id = load->symbol_id;
    }
    return value;
}
IRValue IRBuilder::Dereference(IRValue value){
    value = LoadLocalValue(value);
    IRValue place{};
    place.type = static_cast<const IRPointerType&>(*value.type).element;
    place.is_ptr = true;
    place.address = value.address ? *value.address : IRAddress{IRAddress::Symbol,value.symbol_id};
    return place;
}
// Instructions
// 可以做左值的必须以ptr形式返回
IRValue IRBuilder::BuildInstructions(ASTNode* node,SemanticResult &result){
    if(node == nullptr) return IRValue();
    if(node->kind == UnitType) return IRValue();
    auto materialize = [&](IRValue value, ASTNode* expr){
        if(value.is_ptr) return value;
        auto slot = AllocateResultSlot(expr,result);
        if(slot.type) StoreResult(value,slot);
        return slot;
    };
    auto mask_shift_amount = [this](IRValue amount){
        auto mask = std::make_shared<ArithmeticInstruction>(IRInstruction::And);
        mask->type = amount.type;
        mask->left = amount;
        mask->right.type = amount.type;
        mask->right.is_imm = true;
        mask->right.imm = 31;
        mask->id = symbol_id_counter++;
        cur_block->instructions.push_back(mask);

        IRValue masked{};
        masked.type = amount.type;
        masked.is_symbol = true;
        masked.symbol_id = mask->id;
        return masked;
    };
    // statement无返回值
    if(node->kind == LetStmt){
        // binding
        auto let_stmt_node = static_cast<LetStmtNode*>(node);
        auto value = BuildInstructions(let_stmt_node->expr,result);
        if(BlockTerminated()) return {};
        const auto& binding = result.bindings_table.at(let_stmt_node);
        auto type = GetIRType(binding.type,result);
        if(binding.type.kind == SemanticCheck::TypeInfo::Unit){
            memory[binding.ptr_id] = type;
            scopes[layer][let_stmt_node->name] = binding.ptr_id;
            return {};
        }
        // example: %p0 = alloca i32
        std::shared_ptr<AllocateInstruction> alloca_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloca_inst->type = type;
        alloca_inst->id = binding.ptr_id;
        EmitAlloca(alloca_inst);
        IRValue slot{};
        slot.type = type;
        slot.is_ptr = true;
        slot.address = IRAddress{IRAddress::Slot,alloca_inst->id};
        StoreResult(value,slot);
        scopes[layer][let_stmt_node->name] = alloca_inst->id;
        return IRValue();
    }
    if(node->kind == ExprStmt){
        BuildInstructions(static_cast<ExprStmtNode*>(node)->expr,result);
        return IRValue();
    }
    // 返回imm
    if(node->kind == IntLit){
        IRValue value;
        value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
        value.is_imm = true;
        value.imm = static_cast<IntLitNode*>(node)->value;
        return value;
    }
    // imm
    if(node->kind == BoolLit){
        IRValue value;
        value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
        value.is_imm = true;
        value.imm = static_cast<BoolLitNode*>(node)->value;
        return value;
    }
    // ptr TODO
    if(node->kind == StructExpr){
        // 分配栈槽
        auto struct_expr_node = static_cast<StructExprNode*>(node);
        auto struct_type = result.expressions_table.at(node);
        auto field_order = result.structs_table.at(struct_type.name).field_order;
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(struct_type,result);
        EmitAlloca(alloc_inst);
        // 给结构体分配栈槽的时候，其成员的slot也需要在memory中登记，尚未实现
        // 依次寻找元素地址
        int field_cnt = struct_expr_node->member_name.size();
        for(int i = 0; i < field_cnt; i++){
            std::string field_name = struct_expr_node->member_name[i];
            const auto field = std::find(field_order.begin(),field_order.end(),field_name);
            // 计算指针
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = {IRAddress::Slot,alloc_inst->id};
            getelementptr_inst->target = result.ptr_id_counter++; // 返回的是一个指针
            IRValue value0,value1;
            value0.is_imm = value1.is_imm = true;
            value0.imm = 0;
            value1.imm = field - field_order.begin();
            value0.type = value1.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
            getelementptr_inst->index.push_back(value0);
            getelementptr_inst->index.push_back(value1);
            cur_block->instructions.push_back(getelementptr_inst);
            //
            auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
            store_inst->address = {IRAddress::Slot,getelementptr_inst->target};
            store_inst->value = BuildInstructions(struct_expr_node->expr[i],result);
            if(BlockTerminated()) return {};
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.address = IRAddress{IRAddress::Slot,alloc_inst->id};
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    // ptr TODO
    if(node->kind == ArrayExpr){
        // 先分配数组空间
        auto array_node = static_cast<ArrayExprNode*>(node);
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(result.expressions_table[node],result); // 数组类型 可以是[4 * i32]
        EmitAlloca(alloc_inst);
        // 和struct同理，其内部成员的slot需要登记进memory
        int length = array_node->elements.size();
        for(int i = 0; i < length; i++){
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = {IRAddress::Slot,alloc_inst->id};
            getelementptr_inst->target = result.ptr_id_counter++; // 返回的是一个指针
            IRValue value0,value1;
            value0.is_imm = value1.is_imm = true;
            value0.imm = 0;
            value1.imm = i;
            value0.type = value1.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
            getelementptr_inst->index.push_back(value0);
            getelementptr_inst->index.push_back(value1);
            cur_block->instructions.push_back(getelementptr_inst);
            //
            auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
            store_inst->address = {IRAddress::Slot,getelementptr_inst->target};
            store_inst->value = BuildInstructions(array_node->elements[i],result);
            if(BlockTerminated()) return {};
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.address = IRAddress{IRAddress::Slot,alloc_inst->id};
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    // ptr TODO
    if(node->kind == ArrayRepeat){
        auto array_node = static_cast<ArrayRepeatNode*>(node);
        auto array_type = result.expressions_table.at(node);
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(array_type,result);
        EmitAlloca(alloc_inst);
        // 内部元素空间分配问题
        IRValue value = LoadLocalValue(BuildInstructions(array_node->element,result));
        if(BlockTerminated()) return {};
        for(long long i = 0; i < array_type.length; i++){
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = {IRAddress::Slot,alloc_inst->id};
            getelementptr_inst->target = result.ptr_id_counter++; // 返回的是一个指针
            IRValue value0,value1;
            value0.is_imm = value1.is_imm = true;
            value0.imm = 0;
            value1.imm = i;
            value0.type = value1.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
            getelementptr_inst->index.push_back(value0);
            getelementptr_inst->index.push_back(value1);
            cur_block->instructions.push_back(getelementptr_inst);
            //
            auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
            store_inst->address = {IRAddress::Slot,getelementptr_inst->target};
            store_inst->value = value; //所有值都一样
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.address = IRAddress{IRAddress::Slot,alloc_inst->id};
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    if(node->kind == UnaryExpr){
        auto unary = static_cast<UnaryExprNode*>(node);
        if(unary->op.empty()) return BuildInstructions(unary->expr,result);
        if(unary->op == "!"){
            // 按位取反
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            auto inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Xor);
            inst->type = operand.type;
            inst->left = LoadLocalValue(operand);
            inst->right.type = operand.type;
            inst->right.is_imm = true;
            inst->right.imm = operand.type->type == IRBaseType::I1 ? 1u : 0xffffffffu;
            inst->id = symbol_id_counter++;
            cur_block->instructions.push_back(inst);
            IRValue value{};
            value.type = inst->type;
            value.is_symbol = true;
            value.symbol_id = inst->id;
            return value;
        }
        else if(unary->op == "-"){
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            auto inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Sub);
            inst->type = operand.type;
            inst->right = LoadLocalValue(operand);
            inst->left.type = operand.type;
            inst->left.is_imm = true;
            inst->left.imm = 0;
            inst->id = symbol_id_counter++;
            cur_block->instructions.push_back(inst);
            IRValue value{};
            value.type = inst->type;
            value.is_symbol = true;
            value.symbol_id = inst->id;
            return value;
        }
        else if(unary->op == "&" || unary->op == "&mut"){
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            auto slot = materialize(operand,unary->expr);
            if(slot.type && slot.type->type != IRBaseType::Void){
                IRValue reference{};
                reference.type = GetIRType(result.expressions_table.at(node),result);
                reference.address = slot.address;
                return reference;
            }
        }
        else if(unary->op == "*"){
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            return Dereference(operand);
        }
    }
    else if(node->kind == CastExpr){
        auto cast = static_cast<CastExprNode*>(node);
        auto value = BuildInstructions(cast->expr,result);
        if(cast->types.empty() || !value.type) return value;
        value = LoadLocalValue(value);
        for(auto target_type : cast->types){
            auto type = GetIRType(result.expressions_table.at(target_type),result);
            if(value.type->type == IRBaseType::I1 && type->type == IRBaseType::I32){
                auto inst = std::make_shared<ZeroExtendInstruction>(); // 无符号扩展
                inst->value = value;
                inst->id = symbol_id_counter++;
                cur_block->instructions.push_back(inst);
                value = IRValue{};
                value.is_symbol = true;
                value.symbol_id = inst->id;
            }
            value.type = type;
        }
        return value;
    }
    else if(node->kind == PathExpr){
        auto path_expr_node = static_cast<PathExprNode*>(node);
        if(path_expr_node->segments.size() == 1){
            // 先只考虑单变量情形
            // 是局部变量
            std::string &name = path_expr_node->segments[0].first;
            for(auto it = scopes.rbegin(); it != scopes.rend(); it++){
                // 倒序遍历
                if(it->find(name) != it->end()){
                    IRValue value;
                    value.is_ptr = true;
                    const auto slot_id = it->at(name);
                    value.address = IRAddress{IRAddress::Slot,slot_id};
                    value.type = memory[slot_id];
                    return value;
                }
            }
            // 是函数参数
            for(auto param : top_params){
                if(name == param.first){
                    IRValue value;
                    value.is_symbol = true;
                    value.symbol_id = param.second;
                    value.type = cur_function->params[value.symbol_id];
                    return value;
                }
            }
            // 是全局常量
            if(result.constants_table.find(name) != result.constants_table.end()){
                IRValue value;
                SemanticCheck::TypeInfo const_type = result.expressions_table[path_expr_node];
                if(const_type.kind == SemanticCheck::TypeInfo::I32 || SemanticCheck::TypeInfo::U32 
                || SemanticCheck::TypeInfo::Isize || SemanticCheck::TypeInfo::Usize || SemanticCheck::TypeInfo::Default){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
                    value.imm = const_type.int_val;
                }
                else if(const_type.kind == SemanticCheck::TypeInfo::Bool){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                    value.imm = const_type.bool_val;
                }
                return value;
            }
        }
        else if(path_expr_node->segments.size() == 2){
            // 是结构体关联常量
            std::vector<std::string> method_const_name{};
            method_const_name.push_back(path_expr_node->segments[0].first);
            method_const_name.push_back(path_expr_node->segments[1].first);
            if(constants.find(method_const_name) != constants.end()){
                IRValue value;
                SemanticCheck::TypeInfo const_type = result.expressions_table[path_expr_node];
                if(const_type.kind == SemanticCheck::TypeInfo::I32 || SemanticCheck::TypeInfo::U32 
                || SemanticCheck::TypeInfo::Isize || SemanticCheck::TypeInfo::Usize || SemanticCheck::TypeInfo::Default){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
                    value.imm = const_type.int_val;
                }
                else if(const_type.kind == SemanticCheck::TypeInfo::Bool){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                    value.imm = const_type.bool_val;
                }
                return value;
            }
        }
    }
    else if(node->kind == BinaryExpr){
        auto binary_expr_node = static_cast<BinaryExprNode*>(node);
        if(binary_expr_node->operands.size() == 1){
            // 直接穿透
            return BuildInstructions(binary_expr_node->operands[0],result);
        }
        switch(binary_expr_node->level){
            case 0: { // ||
                auto type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                // 先分配一块空间存结果
                auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
                alloc_inst->type = type;
                alloc_inst->id = result.ptr_id_counter++; // 新分配一块内存
                EmitAlloca(alloc_inst);
                // store一个true进去
                auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                store_inst->address = {IRAddress::Slot,alloc_inst->id};
                IRValue value;
                value.is_imm = true;
                value.type = type;
                value.imm = 1; // 先置结果为true
                store_inst->value = value;
                cur_block->instructions.push_back(store_inst);
                // 有条件跳转分支
                auto cond_br_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                cond_br_inst->cond = BuildInstructions(binary_expr_node->operands[0],result);
                if(BlockTerminated()) return {};
                auto end_block = std::make_shared<IRBasicBlock>();
                end_block->id = symbol_id_counter++;
                cond_br_inst->true_block = end_block->id;
                auto tmp_block = std::make_shared<IRBasicBlock>();
                tmp_block->id = symbol_id_counter++;
                cond_br_inst->false_block = tmp_block->id;
                cur_block->instructions.push_back(cond_br_inst);
                cur_function->basic_blocks[end_block->id] = end_block; 
                cur_function->basic_blocks[tmp_block->id] = tmp_block;
                cur_block = tmp_block;
                // 短路求值的构建
                for(int i = 1; i < binary_expr_node->operands.size() - 1; i++){
                    auto tmp_cond_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                    tmp_cond_inst->cond = BuildInstructions(binary_expr_node->operands[i],result);
                    if(BlockTerminated()) break;
                    tmp_cond_inst->true_block = end_block->id;
                    tmp_block = std::make_shared<IRBasicBlock>();
                    tmp_block->id = symbol_id_counter++;
                    tmp_cond_inst->false_block = tmp_block->id;
                    cur_function->basic_blocks[tmp_block->id] = tmp_block;
                    cur_block->instructions.push_back(tmp_cond_inst);
                    cur_block = tmp_block;
                }
                // 最后一项
                if(!BlockTerminated()){
                    auto last_store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                    last_store_inst->address = store_inst->address;
                    last_store_inst->value = BuildInstructions(binary_expr_node->operands.back(),result);
                    if(!BlockTerminated()){
                        cur_block->instructions.push_back(last_store_inst);
                        EmitBranch(end_block->id);
                    }
                }
                cur_block = end_block;
                // 结尾块先load出来，再返回
                auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                load_inst->address = store_inst->address;
                load_inst->symbol_id = symbol_id_counter++;
                load_inst->value_type = store_inst->value.type;
                cur_block->instructions.push_back(load_inst);
                IRValue return_value;
                return_value.is_symbol = true;
                return_value.symbol_id = load_inst->symbol_id;
                return_value.type = load_inst->value_type;
                return return_value;
            }
            case 1: { // &&
                auto type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                // 先分配一块空间存结果
                auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
                alloc_inst->type = type;
                alloc_inst->id = result.ptr_id_counter++; // 新分配一块内存
                EmitAlloca(alloc_inst);
                // store一个true进去
                auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                store_inst->address = {IRAddress::Slot,alloc_inst->id};
                IRValue value;
                value.is_imm = true;
                value.type = type;
                value.imm = 0; // 先置结果为false
                store_inst->value = value;
                cur_block->instructions.push_back(store_inst);
                // 有条件跳转分支
                auto cond_br_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                cond_br_inst->cond = BuildInstructions(binary_expr_node->operands[0],result);
                if(BlockTerminated()) return {};
                auto end_block = std::make_shared<IRBasicBlock>();
                end_block->id = symbol_id_counter++;
                cond_br_inst->false_block = end_block->id;
                auto tmp_block = std::make_shared<IRBasicBlock>();
                tmp_block->id = symbol_id_counter++;
                cond_br_inst->true_block = tmp_block->id;
                cur_block->instructions.push_back(cond_br_inst);
                cur_function->basic_blocks[end_block->id] = end_block; 
                cur_function->basic_blocks[tmp_block->id] = tmp_block;
                cur_block = tmp_block;
                // 短路求值的构建
                for(int i = 1; i < binary_expr_node->operands.size() - 1; i++){
                    auto tmp_cond_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                    tmp_cond_inst->cond = BuildInstructions(binary_expr_node->operands[i],result);
                    if(BlockTerminated()) break;
                    tmp_cond_inst->false_block = end_block->id;
                    tmp_block = std::make_shared<IRBasicBlock>();
                    tmp_block->id = symbol_id_counter++;
                    tmp_cond_inst->true_block = tmp_block->id;
                    cur_function->basic_blocks[tmp_block->id] = tmp_block;
                    cur_block->instructions.push_back(tmp_cond_inst);
                    cur_block = tmp_block;
                }
                // 最后一项
                if(!BlockTerminated()){
                    auto last_store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                    last_store_inst->address = store_inst->address;
                    last_store_inst->value = BuildInstructions(binary_expr_node->operands.back(),result);
                    if(!BlockTerminated()){
                        cur_block->instructions.push_back(last_store_inst);
                        EmitBranch(end_block->id);
                    }
                }
                cur_block = end_block;
                // 结尾块先load出来，再返回
                auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                load_inst->address = store_inst->address;
                load_inst->symbol_id = symbol_id_counter++;
                load_inst->value_type = store_inst->value.type;
                cur_block->instructions.push_back(load_inst);
                IRValue return_value;
                return_value.is_symbol = true;
                return_value.symbol_id = load_inst->symbol_id;
                return_value.type = load_inst->value_type;
                return return_value;
            }
            case 2: {
                // compare
                if(require_complete && binary_expr_node->operands.size() != 2)
                    throw std::runtime_error("chained comparison lowering is not implemented");
                IRValue left = LoadLocalValue(BuildInstructions(binary_expr_node->operands[0],result));
                if(BlockTerminated()) return {};
                IRValue right = LoadLocalValue(BuildInstructions(binary_expr_node->operands[1],result));
                if(BlockTerminated()) return {};

                auto cmp_inst = std::make_shared<CompareInstruction>(IRInstruction::ICmp);
                cmp_inst->type = left.type;
                cmp_inst->left = left;
                cmp_inst->right = right;
                const auto& op = binary_expr_node->op[0];
                const auto kind = result.expressions_table.at(binary_expr_node->operands[0]).kind;
                const bool is_unsigned = kind == SemanticCheck::TypeInfo::U32 ||
                                         kind == SemanticCheck::TypeInfo::Usize ||
                                         kind == SemanticCheck::TypeInfo::Bool;
                if(op == "==") cmp_inst->cmp_type = CompareInstruction::Eq;
                else if(op == "!=") cmp_inst->cmp_type = CompareInstruction::Neq;
                else if(op == "<") cmp_inst->cmp_type = is_unsigned ? CompareInstruction::Ult : CompareInstruction::Slt;
                else if(op == "<=") cmp_inst->cmp_type = is_unsigned ? CompareInstruction::Ule : CompareInstruction::Sle;
                else if(op == ">") cmp_inst->cmp_type = is_unsigned ? CompareInstruction::Ugt : CompareInstruction::Sgt;
                else cmp_inst->cmp_type = is_unsigned ? CompareInstruction::Uge : CompareInstruction::Sge;
                cmp_inst->id = symbol_id_counter++;
                cur_block->instructions.push_back(cmp_inst);

                IRValue value;
                value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                value.is_symbol = true;
                value.symbol_id = cmp_inst->id;
                return value;
            }
            case 3: case 4: case 5: case 6: case 7: case 8: {
                // 左结合
                IRValue left = LoadLocalValue(BuildInstructions(binary_expr_node->operands[0],result));
                if(BlockTerminated()) return {};
                auto type_it = result.expressions_table.find(node);
                const bool is_unsigned = type_it != result.expressions_table.end() &&
                    (type_it->second.kind == SemanticCheck::TypeInfo::U32 ||
                     type_it->second.kind == SemanticCheck::TypeInfo::Usize);
                size_t num_of_operand = binary_expr_node->operands.size();
                for(int i = 1; i < num_of_operand; i++){
                    IRValue right = LoadLocalValue(BuildInstructions(binary_expr_node->operands[i],result));
                    if(BlockTerminated()) return {};
                    std::shared_ptr<ArithmeticInstruction> arithm_inst;
                    if(binary_expr_node->op[i - 1] == "+"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Add);
                    }
                    else if(binary_expr_node->op[i - 1] == "-"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Sub);
                    }
                    else if(binary_expr_node->op[i - 1] == "*"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Mul);
                    }
                    else if(binary_expr_node->op[i - 1] == "/"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(is_unsigned ? IRInstruction::Udiv : IRInstruction::Sdiv);
                    }
                    else if(binary_expr_node->op[i - 1] == "%"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(is_unsigned ? IRInstruction::Urem : IRInstruction::Srem);
                    }
                    else if(binary_expr_node->op[i - 1] == "|"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Or);
                    }
                    else if(binary_expr_node->op[i - 1] == "^"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Xor);
                    }
                    else if(binary_expr_node->op[i - 1] == "&"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::And);
                    }
                    else if(binary_expr_node->op[i - 1] == "<<"){
                        arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Shl);
                    }
                    else if(binary_expr_node->op[i - 1] == ">>"){
                        // 区分逻辑右移和算数右移
                        if(is_unsigned){
                            arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Lshr);
                        }
                        else{
                            arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Ashr);
                        }
                    }
                    if(!arithm_inst){
                        if(require_complete) throw std::runtime_error("arithmetic operator lowering is not implemented");
                        return IRValue();
                    }
                    arithm_inst->type = left.type;
                    arithm_inst->left = left;
                    if(arithm_inst->op == IRInstruction::Shl || arithm_inst->op == IRInstruction::Lshr || arithm_inst->op == IRInstruction::Ashr){
                        right = mask_shift_amount(right);
                    }
                    arithm_inst->right = right;
                    arithm_inst->id = symbol_id_counter++;
                    cur_block->instructions.push_back(arithm_inst);

                    left = IRValue{};
                    left.is_symbol = true;
                    left.type = arithm_inst->type;
                    left.symbol_id = arithm_inst->id;
                }
                return left;
            }
            default: break;
        }
    }
    else if(node->kind == AssignExpr){
        auto assign_ptr = static_cast<AssignExprNode*>(node);
        if(assign_ptr->right == nullptr){
            return BuildInstructions(assign_ptr->left,result);
        }
        IRValue right = LoadLocalValue(BuildInstructions(assign_ptr->right,result));
        if(BlockTerminated()) return {};
        if(assign_ptr->op != "="){
            while(right.type && right.type->type == IRBaseType::Ptr){
                right = LoadLocalValue(Dereference(right));
            }
        }
        IRValue left = BuildInstructions(assign_ptr->left,result);
        if(BlockTerminated()) return {};
        if(left.is_ptr && left.type && left.type->type == IRBaseType::Void) return {};
        if(assign_ptr->op == "="){
            StoreResult(right,left);
            return IRValue();
        }

        std::shared_ptr<ArithmeticInstruction> arithm_inst;
        const auto type_kind = result.expressions_table.at(assign_ptr->left).kind;
        const bool is_unsigned = type_kind == SemanticCheck::TypeInfo::U32 || type_kind == SemanticCheck::TypeInfo::Usize;
        if(assign_ptr->op == "+=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Add);
        if(assign_ptr->op == "-=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Sub);
        if(assign_ptr->op == "*=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Mul);
        if(assign_ptr->op == "/="){
            arithm_inst = std::make_shared<ArithmeticInstruction>(is_unsigned ? IRInstruction::Udiv : IRInstruction::Sdiv);
        }
        if(assign_ptr->op == "%="){
            arithm_inst = std::make_shared<ArithmeticInstruction>(is_unsigned ? IRInstruction::Urem : IRInstruction::Srem);
        }
        if(assign_ptr->op == "|=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Or);
        if(assign_ptr->op == "&=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::And);
        if(assign_ptr->op == "^=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Xor);
        if(assign_ptr->op == "<<=") arithm_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Shl);
        if(assign_ptr->op == ">>="){
            arithm_inst = std::make_shared<ArithmeticInstruction>(is_unsigned ? IRInstruction::Lshr : IRInstruction::Ashr);
        }

        arithm_inst->left = LoadLocalValue(left);
        if(arithm_inst->op == IRInstruction::Shl || arithm_inst->op == IRInstruction::Lshr || arithm_inst->op == IRInstruction::Ashr){
            right = mask_shift_amount(right);
        }
        arithm_inst->id = symbol_id_counter++;
        arithm_inst->right = right;
        arithm_inst->type = left.type;
        cur_block->instructions.push_back(arithm_inst);
        IRValue arithm_value{};
        arithm_value.type = left.type;
        arithm_value.is_symbol = true;
        arithm_value.symbol_id = arithm_inst->id;
        StoreResult(arithm_value,left);
        return IRValue();
    }
    else if(node->kind == CallExpr){
        auto call_ptr = static_cast<CallExprNode*>(node);
        auto path = result.calls_table.find(call_ptr);
        if(path != result.calls_table.end() && path->second.size() == 1){
            auto func = result.functions_table.find(path->second.front());
            if(func == result.functions_table.end()) throw std::runtime_error("unresolved call target");
            auto call = std::make_shared<CallInstruction>(IRInstruction::Call);
            call->name = path->second.front();
            call->return_type = GetIRType(*func->second.return_type,result);
            for(auto arg_node : call_ptr->args){
                IRValue arg = LoadLocalValue(BuildInstructions(arg_node,result));
                if(BlockTerminated()) return {};
                if(require_complete && !arg.type) throw std::runtime_error("call argument lowering is not implemented");
                call->params.push_back(arg);
            }
            IRValue value;
            if(call->return_type->type != IRBaseType::Void){
                call->id = symbol_id_counter++;
                value.type = call->return_type;
                value.is_symbol = true;
                value.symbol_id = call->id;
            }
            cur_block->instructions.push_back(call);
            return value;
        }
    }
    else if(node->kind == MethodCallExpr){
        // p.f()
        auto methodcall_node = static_cast<MethodCallExprNode*>(node);
        // TODO
    }
    else if(node->kind == FieldExpr){
        // p.x
        auto field_node = static_cast<FieldExprNode*>(node);
        IRValue receiver = BuildInstructions(field_node->receiver,result);
        if(BlockTerminated()) return {};
        while(receiver.type->type == IRBaseType::Ptr) receiver = Dereference(receiver);
        receiver = materialize(receiver,field_node->receiver);
        const auto& struct_name = static_cast<const IRStructType&>(*receiver.type).name;
        const auto& fields = result.structs_table.at(struct_name).field_order;
        const auto field = std::find(fields.begin(),fields.end(),field_node->name);
        //
        auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
        getelementptr_inst->start = *receiver.address;
        getelementptr_inst->type = receiver.type;
        getelementptr_inst->target = result.ptr_id_counter++;
        IRValue index0,index1;
        index0.type = index1.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
        index0.is_imm = index1.is_imm = true;
        index0.imm = 0;
        index1.imm = field - fields.begin();
        getelementptr_inst->index.push_back(index0);
        getelementptr_inst->index.push_back(index1);
        cur_block->instructions.push_back(getelementptr_inst);
        //
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.address = IRAddress{IRAddress::Slot,getelementptr_inst->target};
        ret_value.type = GetIRType(result.expressions_table.at(node),result);
        return ret_value;
    }
    else if(node->kind == IndexExpr){
        // a[i]
        auto index_node = static_cast<IndexExprNode*>(node);
        IRValue base = BuildInstructions(index_node->base,result);
        if(BlockTerminated()) return {};
        while(base.type->type == IRBaseType::Ptr) base = Dereference(base);
        if(base.type->type == IRBaseType::Array){
            base = materialize(base,index_node->base);
            auto index = LoadLocalValue(BuildInstructions(index_node->index,result));
            if(BlockTerminated()) return {};
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = base.type;
            getelementptr_inst->start = *base.address;
            getelementptr_inst->target = result.ptr_id_counter++;
            IRValue index0;
            index0.is_imm = true;
            index0.imm = 0;
            index0.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
            getelementptr_inst->index.push_back(index0);
            getelementptr_inst->index.push_back(index);
            cur_block->instructions.push_back(getelementptr_inst);
            //
            IRValue ret_value;
            ret_value.is_ptr = true;
            ret_value.address = IRAddress{IRAddress::Slot,getelementptr_inst->target};
            ret_value.type = std::static_pointer_cast<IRArrayType>(base.type)->element; // 元素的类型
            return ret_value;
        }
    }
    else if(node->kind == BlockExpr){
        auto block = static_cast<BlockExprNode*>(node);
        scopes.emplace_back();
        layer++;
        for(auto stmt : block->statements){
            BuildInstructions(stmt,result);
            if(BlockTerminated()) break;
        }
        IRValue value{};
        if(!BlockTerminated()) value = BuildInstructions(block->return_expression,result);
        scopes.pop_back();
        layer--;
        return value;
    }
    else if(node->kind == IfExpr){
        auto if_node = static_cast<IfExprNode*>(node);
        auto cond = LoadLocalValue(BuildInstructions(if_node->condition,result));
        if(BlockTerminated()) return {};

        auto result_slot = AllocateResultSlot(node,result);
        auto then_block = NewBlock();
        auto end_block = NewBlock();
        auto else_block = if_node->else_block ? NewBlock() : end_block;
        auto cond_br = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
        cond_br->cond = cond;
        cond_br->true_block = then_block->id;
        cond_br->false_block = else_block->id;
        cur_block->instructions.push_back(cond_br);

        bool reaches_end = !if_node->else_block;
        auto build_arm = [&](const std::shared_ptr<IRBasicBlock>& block, ASTNode* arm){
            cur_function->basic_blocks.emplace(block->id,block);
            cur_block = block;
            auto value = BuildInstructions(arm,result);
            if(BlockTerminated()) return;
            if(result_slot.type) StoreResult(value,result_slot);
            EmitBranch(end_block->id);
            reaches_end = true;
        };
        build_arm(then_block,if_node->if_block);
        if(if_node->else_block) build_arm(else_block,if_node->else_block);

        if(!reaches_end) return {};
        cur_function->basic_blocks.emplace(end_block->id,end_block);
        cur_block = end_block;
        if(result_slot.type && (result_slot.type->type == IRBaseType::Struct || result_slot.type->type == IRBaseType::Array))
            return result_slot;
        return LoadLocalValue(result_slot);
    }
    else if(node->kind == LoopExpr){
        auto loop_node = static_cast<LoopExprNode*>(node);
        auto result_slot = AllocateResultSlot(node,result);
        auto body = NewBlock();
        auto exit = NewBlock();
        cur_function->basic_blocks.emplace(body->id,body);
        EmitBranch(body->id);

        cur_block = body;
        loop_stack.push_back({body->id,exit,result_slot});
        BuildInstructions(loop_node->content,result);
        loop_stack.pop_back();
        if(!BlockTerminated()) EmitBranch(body->id);

        // 只有实际生成的 break 才会登记退出块。
        if(cur_function->basic_blocks.find(exit->id) == cur_function->basic_blocks.end())
            return {};
        cur_block = exit;
        if(result_slot.type && (result_slot.type->type == IRBaseType::Struct || result_slot.type->type == IRBaseType::Array))
            return result_slot;
        return LoadLocalValue(result_slot);
    }
    else if(node->kind == WhileExpr){
        auto while_node = static_cast<WhileExprNode*>(node);
        auto condition_block = NewBlock();
        auto body_block = NewBlock();
        auto exit_block = NewBlock();
        EmitBranch(condition_block->id);
        cur_block = condition_block;
        //
        loop_stack.push_back({condition_block->id,exit_block});
        IRValue cond = BuildInstructions(while_node->condition,result);
        cur_function->basic_blocks[condition_block->id] = condition_block;
        if(BlockTerminated()){
            loop_stack.pop_back();
            return {};
        }
        cond = LoadLocalValue(cond);
        auto cond_br_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
        cond_br_inst->cond = cond;
        cond_br_inst->true_block = body_block->id;
        cond_br_inst->false_block = exit_block->id;
        cur_block->instructions.push_back(cond_br_inst);
        //
        cur_block = body_block;
        cur_function->basic_blocks[body_block->id] = body_block;
        BuildInstructions(while_node->content,result);
        if(!BlockTerminated()){
            EmitBranch(condition_block->id);
        }
        //
        cur_block = exit_block;
        loop_stack.pop_back();
        cur_function->basic_blocks[exit_block->id] = exit_block;
        return IRValue(); // while循环没有返回值
    }
    else if(node->kind == BreakExpr){
        auto value = BuildInstructions(static_cast<BreakExprNode*>(node)->expr,result);
        if(BlockTerminated()) return {};

        const auto& loop = loop_stack.back();
        if(loop.result_slot.type) StoreResult(value,loop.result_slot);
        cur_function->basic_blocks.emplace(loop.exit->id,loop.exit);
        EmitBranch(loop.exit->id);
        return {};
    }
    else if(node->kind == ContinueExpr){
        EmitBranch(loop_stack.back().header);
        return {};
    }
    else if(node->kind == ReturnExpr){
        auto value = BuildInstructions(static_cast<ReturnExprNode*>(node)->expr,result);
        if(BlockTerminated()) return {};
        if(require_complete && cur_function->return_type->type != IRBaseType::Void && !value.type)
            throw std::runtime_error("non-void function has no lowered return value");
        auto ret = std::make_shared<ReturnInstruction>(IRInstruction::Ret);
        ret->return_value = LoadLocalValue(value);
        cur_block->instructions.push_back(ret);
        return {};
    }
    if(require_complete) throw std::runtime_error("IR lowering does not support AST kind " + std::to_string(node->kind));
    return IRValue();
}
