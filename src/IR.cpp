#include "IR.h"
#include "IRInstruction.h"
#include "IRType.h"
#include <algorithm>
#include <memory>
#include <stdexcept>
// 类型定义（Type Definitions）：主要是 struct 类型
// 全局变量与常量（Global Variables / Constants）
// 函数声明（Function Declarations）：包括外部函数
// 函数定义（Function Definitions）：包含具体 BasicBlock 和 Instruction
void IRBuilder::BuildIR(CrateNode* node,SemanticResult& result, bool complete){
    require_complete = complete;
    // 构建所有函数块
    for(auto func : result.functions_table){
        auto ir_func = std::make_shared<IRFunction>();
        ir_func->return_type = GetIRType(*func.second.return_type,result);
        functions[func.first] = ir_func;
    }
    // 构建所有常量
    for(auto constant : result.constants_table){
        constants[constant.first] = GetIRType(*constant.second.type,result);
    }
    // 构建所有结构体
    for(auto struc : result.structs_table){
        auto ir_struct = std::make_shared<IRStruct>();
        for(auto field_name : struc.second.field_order){
            ir_struct->fields.push_back(GetIRType(*struc.second.fields[field_name],result));
        }
        structs[struc.first] = ir_struct;
    }
    // 进入每个函数构建基本块
    for(auto item : node->items){
        if(item->kind == FnItem){
            auto func_node = static_cast<FnItemNode*>(item);
            scopes.clear();
            scopes.emplace_back();
            top_params.clear();
            memory.clear();
            layer = 0;
            symbol_id_counter = 0;
            cur_function = functions[func_node->name]; // 全局函数名
            for(auto param : result.functions_table[func_node->name].params){
                cur_function->params[symbol_id_counter] = GetIRType(*param.second->type,result);
                top_params[param.first] = symbol_id_counter++; // 函数传入参数编号和临时变量同一个系统
            }
            BuildBasicBlocks(func_node,result);
        }
    }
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
    if(require_complete && type.kind != SemanticCheck::TypeInfo::Unit)
        throw std::runtime_error("LLVM lowering does not support this type yet");
    return std::make_unique<IRBaseType>(IRBaseType::Void);
    
}
void IRBuilder::BuildBasicBlocks(FnItemNode* node,SemanticResult &result){
    // 默认entry的blockID为0
    auto block = std::make_shared<IRBasicBlock>();
    block->id = symbol_id_counter++;
    cur_block = block;
    cur_function->basic_blocks[0] = cur_block;
    auto block_ptr = static_cast<BlockExprNode*>(node->blockExpr);
    for(auto stmt : block_ptr->statements){
        BuildInstructions(stmt,result);
        // 已经存在return statement
        if(!cur_block->instructions.empty() && cur_block->instructions.back()->op == IRInstruction::Ret) break;
    }
    if(cur_block->instructions.empty() || cur_block->instructions.back()->op != IRInstruction::Ret){
        auto ret = std::make_shared<ReturnInstruction>(IRInstruction::Ret);
        if(block_ptr->return_expression) ret->return_value = BuildInstructions(block_ptr->return_expression,result);
        if(ret->return_value.is_ptr){
            auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
            load->value_type = ret->return_value.type;
            load->slot_id = ret->return_value.slot_id;
            load->symbol_id = symbol_id_counter++;
            cur_block->instructions.push_back(load);
            ret->return_value.is_ptr = false;
            ret->return_value.is_symbol = true;
            ret->return_value.symbol_id = load->symbol_id;
        }
        if(require_complete && cur_function->return_type->type != IRBaseType::Void && !ret->return_value.type){
            throw std::runtime_error("non-void function has no lowered return value");
        }
        cur_block->instructions.push_back(ret);
    }
}
IRValue IRBuilder::BuildInstructions(ASTNode* node,SemanticResult &result){
    if(node == nullptr) return IRValue();
    if(node->kind == UnitType) return IRValue();
    // 从内存里load一个值出来，封装成函数
    auto loadLocalValue = [this](IRValue value){
        if(value.is_ptr){
            auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
            load->value_type = value.type;
            load->slot_id = value.slot_id;
            load->symbol_id = symbol_id_counter++;
            cur_block->instructions.push_back(load);
            value.is_ptr = false;
            value.is_symbol = true;
            value.symbol_id = load->symbol_id;
        }
        return value;
    };
    if(node->kind == LetStmt){
        // binding
        auto let_stmt_node = static_cast<LetStmtNode*>(node);
        // example: %p0 = alloca i32
        std::shared_ptr<AllocateInstruction> alloca_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloca_inst->type = GetIRType(result.bindings_table[let_stmt_node].type,result);
        alloca_inst->id = result.bindings_table[let_stmt_node].ptr_id;
        memory[alloca_inst->id] = alloca_inst->type;
        // example: store i32 1, ptr %p0
        std::shared_ptr<StoreInstruction> store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
        // store可能是一个%v 也可能是立即数 
        // AST越底层的在lowering时需要被优先调用
        store_inst->value = BuildInstructions(let_stmt_node->expr,result); // 递归调用 
        if(store_inst->value.is_ptr){
            auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
            load->value_type = store_inst->value.type;
            load->slot_id = store_inst->value.slot_id;
            load->symbol_id = symbol_id_counter++;
            cur_block->instructions.push_back(load);
            store_inst->value.is_ptr = false;
            store_inst->value.is_symbol = true;
            store_inst->value.symbol_id = load->symbol_id;
        }
        if(require_complete && !store_inst->value.type){
            throw std::runtime_error("initializer lowering is not implemented");
        }
        store_inst->slot_id = alloca_inst->id;
        cur_block->instructions.push_back(alloca_inst);
        cur_block->instructions.push_back(store_inst);
        scopes[layer][let_stmt_node->name] = alloca_inst->id;
        return IRValue();
    }
    else if(node->kind == ExprStmt){
        BuildInstructions(static_cast<ExprStmtNode*>(node)->expr,result);
        return IRValue();
    }
    else if(node->kind == IntLit){
        IRValue value;
        value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
        value.is_imm = true;
        value.imm = static_cast<IntLitNode*>(node)->value;
        return value;
    }
    else if(node->kind == BoolLit){
        IRValue value;
        value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
        value.is_imm = true;
        value.imm = static_cast<BoolLitNode*>(node)->value;
        return value;
    }
    else if(node->kind == StructExpr){
        auto struct_expr_node = static_cast<StructExprNode*>(node);
        const auto& struct_type = result.expressions_table.at(node);
        const auto& field_order = result.structs_table.at(struct_type.name).field_order;
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(struct_type,result);
        cur_block->instructions.push_back(alloc_inst);
        // 依次寻找元素地址
        int field_cnt = struct_expr_node->member_name.size();
        for(int i = 0; i < field_cnt; i++){
            const auto& field_name = struct_expr_node->member_name[i];
            const auto field = std::find(field_order.begin(),field_order.end(),field_name);
            if(field == field_order.end())
                throw std::runtime_error("unknown struct field: " + field_name);
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = alloc_inst->id;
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
            store_inst->slot_id = getelementptr_inst->target;
            store_inst->value = BuildInstructions(struct_expr_node->expr[i],result);
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.slot_id = alloc_inst->id;
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    else if(node->kind == ArrayExpr){
        // 先分配数组空间
        auto array_node = static_cast<ArrayExprNode*>(node);
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(result.expressions_table[node],result); // 数组类型 可以是[4 * i32]
        cur_block->instructions.push_back(alloc_inst);
        int length = array_node->elements.size();
        for(int i = 0; i < length; i++){
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = alloc_inst->id;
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
            store_inst->slot_id = getelementptr_inst->target;
            store_inst->value = BuildInstructions(array_node->elements[i],result);
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.slot_id = alloc_inst->id;
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    else if(node->kind == ArrayRepeat){
        auto array_node = static_cast<ArrayRepeatNode*>(node);
        const auto& array_type = result.expressions_table.at(node);
        auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
        alloc_inst->id = result.ptr_id_counter++;
        alloc_inst->type = GetIRType(array_type,result);
        cur_block->instructions.push_back(alloc_inst);
        IRValue value = loadLocalValue(BuildInstructions(array_node->element,result));
        for(long long i = 0; i < array_type.length; i++){
            auto getelementptr_inst = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
            getelementptr_inst->type = alloc_inst->type;
            getelementptr_inst->start = alloc_inst->id;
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
            store_inst->slot_id = getelementptr_inst->target;
            store_inst->value = value; //所有值都一样
            cur_block->instructions.push_back(store_inst);
        }
        IRValue ret_value;
        ret_value.is_ptr = true;
        ret_value.slot_id = alloc_inst->id;
        ret_value.type = alloc_inst->type;
        return ret_value;
    }
    else if(node->kind == UnaryExpr){
        auto unary = static_cast<UnaryExprNode*>(node);
        if(unary->op.empty()) return BuildInstructions(unary->expr,result);
        if(unary->op == "!"){
            auto operand = BuildInstructions(unary->expr,result);
            if(operand.type && operand.type->type == IRBaseType::I1){
                auto inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Xor);
                inst->type = operand.type;
                inst->left = loadLocalValue(operand);
                inst->right.type = operand.type;
                inst->right.is_imm = true;
                inst->right.imm = 1;
                inst->id = symbol_id_counter++;
                cur_block->instructions.push_back(inst);
                IRValue value{};
                value.type = inst->type;
                value.is_symbol = true;
                value.symbol_id = inst->id;
                return value;
            }
            else if(operand.type->type == IRBaseType::I32){
                auto inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Xor);
                inst->type = operand.type;
                inst->left = loadLocalValue(operand);
                inst->right.type = operand.type;
                inst->right.is_imm = true;
                inst->right.imm = 0xffffffff;
                inst->id = symbol_id_counter++;
                cur_block->instructions.push_back(inst);
                IRValue value{};
                value.type = inst->type;
                value.is_symbol = true;
                value.symbol_id = inst->id;
                return value;
            }
        }
        else if(unary->op == "-"){
            auto operand = BuildInstructions(unary->expr,result);
            auto inst = std::make_shared<ArithmeticInstruction>(IRInstruction::Sub);
            inst->type = operand.type;
            inst->right = loadLocalValue(operand);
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
    }
    else if(node->kind == CastExpr){
        auto cast = static_cast<CastExprNode*>(node);
        auto value = BuildInstructions(cast->expr,result);
        if(cast->types.empty() || !value.type) return value;
        value = loadLocalValue(value);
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
                    value.slot_id = (*it)[name];
                    value.type = memory[value.slot_id];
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

        }
        else if(path_expr_node->segments.size() == 2){
            // TODO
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
                cur_block->instructions.push_back(alloc_inst);
                // store一个true进去
                auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                store_inst->slot_id = alloc_inst->id;
                IRValue value;
                value.is_imm = true;
                value.type = type;
                value.imm = 1; // 先置结果为true
                store_inst->value = value;
                cur_block->instructions.push_back(store_inst);
                // 有条件跳转分支
                auto cond_br_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                cond_br_inst->cond = BuildInstructions(binary_expr_node->operands[0],result);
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
                    tmp_cond_inst->true_block = end_block->id;
                    tmp_block = std::make_shared<IRBasicBlock>();
                    tmp_block->id = symbol_id_counter++;
                    tmp_cond_inst->false_block = tmp_block->id;
                    cur_function->basic_blocks[tmp_block->id] = tmp_block;
                    cur_block->instructions.push_back(tmp_cond_inst);
                    cur_block = tmp_block;
                }
                // 最后一项
                auto last_store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                last_store_inst->slot_id = store_inst->slot_id;
                last_store_inst->value = BuildInstructions(binary_expr_node->operands[binary_expr_node->operands.size() - 1],result);
                cur_block->instructions.push_back(last_store_inst);
                auto br_inst = std::make_shared<BranchInstruction>(IRInstruction::Br);
                br_inst->next_block = end_block->id;
                cur_block->instructions.push_back(br_inst);
                cur_block = end_block;
                // 结尾块先load出来，再返回
                auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                load_inst->slot_id = store_inst->slot_id;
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
                cur_block->instructions.push_back(alloc_inst);
                // store一个true进去
                auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                store_inst->slot_id = alloc_inst->id;
                IRValue value;
                value.is_imm = true;
                value.type = type;
                value.imm = 0; // 先置结果为false
                store_inst->value = value;
                cur_block->instructions.push_back(store_inst);
                // 有条件跳转分支
                auto cond_br_inst = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
                cond_br_inst->cond = BuildInstructions(binary_expr_node->operands[0],result);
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
                    tmp_cond_inst->false_block = end_block->id;
                    tmp_block = std::make_shared<IRBasicBlock>();
                    tmp_block->id = symbol_id_counter++;
                    tmp_cond_inst->true_block = tmp_block->id;
                    cur_function->basic_blocks[tmp_block->id] = tmp_block;
                    cur_block->instructions.push_back(tmp_cond_inst);
                    cur_block = tmp_block;
                }
                // 最后一项
                auto last_store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
                last_store_inst->slot_id = store_inst->slot_id;
                last_store_inst->value = BuildInstructions(binary_expr_node->operands[binary_expr_node->operands.size() - 1],result);
                cur_block->instructions.push_back(last_store_inst);
                auto br_inst = std::make_shared<BranchInstruction>(IRInstruction::Br);
                br_inst->next_block = end_block->id;
                cur_block->instructions.push_back(br_inst);
                cur_block = end_block;
                // 结尾块先load出来，再返回
                auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                load_inst->slot_id = store_inst->slot_id;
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
                IRValue left = BuildInstructions(binary_expr_node->operands[0],result);
                IRValue right = BuildInstructions(binary_expr_node->operands[1],result);

                if(left.is_ptr){
                    auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                    load_inst->value_type = left.type;
                    load_inst->slot_id = left.slot_id;
                    load_inst->symbol_id = symbol_id_counter++;
                    cur_block->instructions.push_back(load_inst);
                    left.is_ptr = false;
                    left.is_symbol = true;
                    left.symbol_id = load_inst->symbol_id;
                }
                if(right.is_ptr){
                    auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                    load_inst->value_type = right.type;
                    load_inst->slot_id = right.slot_id;
                    load_inst->symbol_id = symbol_id_counter++;
                    cur_block->instructions.push_back(load_inst);
                    right.is_ptr = false;
                    right.is_symbol = true;
                    right.symbol_id = load_inst->symbol_id;
                }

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
                IRValue left = BuildInstructions(binary_expr_node->operands[0],result);
                auto type_it = result.expressions_table.find(node);
                const bool is_unsigned = type_it != result.expressions_table.end() &&
                    (type_it->second.kind == SemanticCheck::TypeInfo::U32 ||
                     type_it->second.kind == SemanticCheck::TypeInfo::Usize);
                size_t num_of_operand = binary_expr_node->operands.size();
                for(int i = 1; i < num_of_operand; i++){
                    IRValue right = BuildInstructions(binary_expr_node->operands[i],result);
                    if(left.is_ptr){
                        auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                        load_inst->value_type = memory[left.slot_id];
                        load_inst->slot_id = left.slot_id;
                        load_inst->symbol_id = symbol_id_counter++;
                        cur_block->instructions.push_back(load_inst);
                        // 
                        left.is_ptr = false;
                        left.is_symbol = true;
                        left.symbol_id = load_inst->symbol_id;
                    }
                    if(right.is_ptr){
                        auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
                        load_inst->value_type = memory[right.slot_id];
                        load_inst->slot_id = right.slot_id;
                        load_inst->symbol_id = symbol_id_counter++;
                        cur_block->instructions.push_back(load_inst);
                        // 
                        right.is_ptr = false;
                        right.is_symbol = true;
                        right.symbol_id = load_inst->symbol_id;
                    }
                    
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
                        // 防止位移量超出32
                        auto and_inst = std::make_shared<ArithmeticInstruction>(IRInstruction::And);
                        and_inst->type = right.type;
                        and_inst->left = right;
                        IRValue tmp_value;
                        tmp_value.is_imm = true;
                        tmp_value.imm = 31;
                        tmp_value.type = and_inst->type;
                        and_inst->right = tmp_value;
                        and_inst->id = symbol_id_counter++;
                        cur_block->instructions.push_back(and_inst);
                        IRValue new_right;
                        new_right.is_symbol = true;
                        new_right.type = and_inst->type;
                        new_right.symbol_id = and_inst->id;
                        arithm_inst->right = new_right;
                    }
                    else{
                        arithm_inst->right = right;
                    }
                    arithm_inst->id = symbol_id_counter++;
                    cur_block->instructions.push_back(arithm_inst);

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
        IRValue left = BuildInstructions(assign_ptr->left,result);
        IRValue right = BuildInstructions(assign_ptr->right,result);
        auto store_inst = std::make_shared<StoreInstruction>(IRInstruction::Store);
        if(right.is_ptr){
            // 把内存里的值load出来
            auto load_inst = std::make_shared<LoadInstruction>(IRInstruction::Load);
            load_inst->symbol_id = symbol_id_counter++;
            load_inst->value_type = right.type;
            load_inst->slot_id = right.slot_id;
            cur_block->instructions.push_back(load_inst);
            //
            IRValue value;
            value.is_symbol = true;
            value.type = right.type;
            value.symbol_id = load_inst->symbol_id;
            //
            store_inst->value = value;
            store_inst->slot_id = left.slot_id;
            
        }
        else if(right.is_imm || right.is_symbol){
            store_inst->value = right;
            store_inst->slot_id = left.slot_id;
        }
        cur_block->instructions.push_back(store_inst);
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
                IRValue arg = BuildInstructions(arg_node,result);
                if(arg.is_ptr){
                    auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
                    load->value_type = arg.type;
                    load->slot_id = arg.slot_id;
                    load->symbol_id = symbol_id_counter++;
                    cur_block->instructions.push_back(load);
                    arg.is_ptr = false;
                    arg.is_symbol = true;
                    arg.symbol_id = load->symbol_id;
                }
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
        // TODO
    }
    else if(node->kind == FieldExpr){
        // TODO
    }
    else if(node->kind == IndexExpr){
        // TODO
    }
    else if(node->kind == ReturnExpr){
        auto ret = std::make_shared<ReturnInstruction>(IRInstruction::Ret);
        ret->return_value = BuildInstructions(static_cast<ReturnExprNode*>(node)->expr,result);
        if(ret->return_value.is_ptr){
            auto load = std::make_shared<LoadInstruction>(IRInstruction::Load);
            load->value_type = ret->return_value.type;
            load->slot_id = ret->return_value.slot_id;
            load->symbol_id = symbol_id_counter++;
            cur_block->instructions.push_back(load);
            ret->return_value.is_ptr = false;
            ret->return_value.is_symbol = true;
            ret->return_value.symbol_id = load->symbol_id;
        }
        cur_block->instructions.push_back(ret);
        return IRValue();
    }
    if(require_complete) throw std::runtime_error("IR lowering does not support AST kind " + std::to_string(node->kind));
    return IRValue();
}
