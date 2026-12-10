#include "IR.h"
#include "AST.h"
#include "IRInstruction.h"
#include "IRType.h"
#include <algorithm>
#include <memory>
#include <stdexcept>

namespace {

IRValue Immediate(uint32_t value, IRBaseType::Type kind = IRBaseType::I32){
    IRValue operand{};
    operand.type = std::make_shared<IRPrimaryType>(kind);
    operand.is_imm = true;
    operand.imm = value;
    return operand;
}

IRValue SymbolValue(std::shared_ptr<IRBaseType> type, SymbolID id){
    IRValue value{};
    value.type = type;
    value.is_symbol = true;
    value.symbol_id = id;
    return value;
}

std::shared_ptr<IRPointerType> PointerTo(std::shared_ptr<IRBaseType> element){
    auto pointer = std::make_shared<IRPointerType>(IRBaseType::Ptr);
    pointer->element = element;
    return pointer;
}

IRValue SizeOf(std::shared_ptr<IRBaseType> type){
    IRValue size{};
    size.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
    size.size_of = type;
    return size;
}

std::string ValueTypeName(const SemanticCheck::TypeInfo& type){
    using Kind = SemanticCheck::TypeInfo;
    switch(type.kind){
        case Kind::Struct: return "struct." + type.name;
        case Kind::Array: return "array." + std::to_string(type.length) + "." + ValueTypeName(*type.element);
        case Kind::Box: return "box." + ValueTypeName(*type.element);
        case Kind::Vec: return "vec." + ValueTypeName(*type.element);
        case Kind::Ref: return (type.is_mut ? "mutref." : "ref.") + ValueTypeName(*type.element);
        default: return std::to_string(type.kind);
    }
}

}
// 类型定义（Type Definitions）：主要是 struct 类型
// 全局变量与常量（Global Variables / Constants）
// 函数声明（Function Declarations）：包括外部函数
// 函数定义（Function Definitions）：包含具体 BasicBlock 和 Instruction
void IRBuilder::BuildIR(CrateNode* node,SemanticResult& result){
    // 构建所有函数块
    auto register_function = [&](SymbolPath path, const SemanticCheck::FunctionInfo& signature){
        auto ir_func = std::make_shared<IRFunction>();
        ir_func->return_type = GetIRType(*signature.return_type,result);
        functions.emplace(std::move(path),ir_func);
    };
    for(const auto& [name,signature] : result.functions_table){
        register_function({name},signature);
    }
    // 构建所有常量
    for(auto constant : result.constants_table){
        std::vector<std::string> const_name;
        const_name.push_back(constant.first);
        auto ir_const = std::make_shared<IRConstant>();
        ir_const->type = GetIRType(*constant.second.type,result);
        ir_const->value = GetConstValue(constant.second,result);
        constants[const_name] = ir_const;
    }
    // 构建所有结构体
    for(auto struc : result.structs_table){
        for(const auto& [name,signature] : struc.second.methods){
            register_function({struc.first,name},*signature);
        }
        auto ir_struct = std::make_shared<IRStruct>();
        for(auto field_name : struc.second.field_order){
            ir_struct->fields.push_back(GetIRType(*struc.second.fields[field_name],result));
        }
        // 结构体携带的常量
        for(auto constant: struc.second.consts){
            std::vector<std::string> const_name{};
            const_name.push_back(struc.first);
            const_name.push_back(constant.first);
            auto ir_const = std::make_shared<IRConstant>();
            ir_const->type = GetIRType(*constant.second->type,result);
            ir_const->value = GetConstValue(*constant.second,result);
            constants[const_name] = ir_const;
        }
        structs[struc.first] = ir_struct;
    }
    // 进入每个函数构建基本块
    auto build_function = [&](FnItemNode* func_node, const SymbolPath& path,
                              const SemanticCheck::FunctionInfo& signature){
        EnterFunctionInit();
        cur_function = functions.at(path);
        current_impl_type = path.size() == 2 ? path.front() : std::string{};
        for(const auto& [name,param] : signature.params){
            cur_function->params[symbol_id_counter] = GetIRType(*param->type,result);
            top_params[name] = symbol_id_counter++;
        }
        BuildBasicBlocks(func_node,signature,result);
    };
    for(auto item : node->items){
        if(item->kind == FnItem){
            auto func_node = static_cast<FnItemNode*>(item);
            build_function(func_node,{func_node->name},result.functions_table.at(func_node->name));
        }
        else if(item->kind == ImplItem){
            auto impl = static_cast<ImplItemNode*>(item);
            const auto& owner = static_cast<PathTypeNode*>(impl->type)->segments.front().first;
            const auto& methods = result.structs_table.at(owner).methods;
            for(auto associated : impl->associatedItems){
                if(associated->kind != FnItem) continue;
                auto func_node = static_cast<FnItemNode*>(associated);
                build_function(func_node,{owner,func_node->name},*methods.at(func_node->name));
            }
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
        return PointerTo(GetIRType(*type.element,result));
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
    if(type.kind == SemanticCheck::TypeInfo::Vec){
        return std::make_shared<IRVecType>(GetIRType(*type.element,result));
    }
    return std::make_unique<IRBaseType>(IRBaseType::Void);
}
void IRBuilder::BuildBasicBlocks(FnItemNode* node,const SemanticCheck::FunctionInfo& signature,SemanticResult &result){
    cur_block = NewBlock();
    cur_function->basic_blocks[0] = cur_block;
    for(const auto& [name,param] : signature.params){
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
IRValue IRBuilder::AllocateSlot(std::shared_ptr<IRBaseType> type, SemanticResult& result){
    auto alloc_inst = std::make_shared<AllocateInstruction>(IRInstruction::Alloca);
    alloc_inst->type = type;
    alloc_inst->id = result.ptr_id_counter++;
    EmitAlloca(alloc_inst);
    IRValue slot{};
    slot.type = alloc_inst->type;
    slot.is_ptr = true;
    slot.address = IRAddress{IRAddress::Slot,alloc_inst->id};
    return slot;
}
IRValue IRBuilder::AllocateResultSlot(ASTNode* node,SemanticResult &result){
    const auto& type = result.expressions_table.at(node);
    if(type.kind == SemanticCheck::TypeInfo::Unit || type.kind == SemanticCheck::TypeInfo::Never)
        return {};
    auto ir_type = GetIRType(type,result);
    if(ir_type->type == IRBaseType::Void) return {};
    return AllocateSlot(ir_type,result);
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
IRValue IRBuilder::CoerceReference(IRValue value, const SemanticCheck::TypeInfo& actual,
                                   const SemanticCheck::TypeInfo& expected, SemanticResult& result){
    using Kind = SemanticCheck::TypeInfo;
    if(actual.kind != Kind::Ref || expected.kind != Kind::Ref ||
       SemanticCheck::IsTypeEqual(*actual.element,*expected.element)) return value;

    auto pointee = actual.element;
    value = Dereference(value);
    while(!SemanticCheck::IsTypeEqual(*pointee,*expected.element)){
        value = Dereference(value);
        pointee = pointee->element;
    }
    value.is_ptr = false;
    value.type = GetIRType(expected,result);
    return value;
}
IRValue IRBuilder::Materialize(IRValue value, SemanticResult& result){
    if(value.is_ptr) return value;
    auto slot = AllocateSlot(value.type,result);
    StoreResult(value,slot);
    return slot;
}
IRValue IRBuilder::Project(IRValue base, std::vector<IRValue> indices,
                          std::shared_ptr<IRBaseType> type, SemanticResult& result){
    auto gep = std::make_shared<GetElementPointerInstruction>(IRInstruction::Getelementptr);
    gep->type = base.type;
    gep->start = *base.address;
    gep->target = result.ptr_id_counter++;
    gep->index = std::move(indices);
    cur_block->instructions.push_back(gep);

    IRValue slot{};
    slot.type = type;
    slot.is_ptr = true;
    slot.address = IRAddress{IRAddress::Slot,gep->target};
    return slot;
}
IRValue IRBuilder::EmitArithmetic(IRInstruction::OpType op, IRValue left, IRValue right){
    auto inst = std::make_shared<ArithmeticInstruction>(op);
    inst->type = left.type;
    inst->left = left;
    inst->right = right;
    inst->id = symbol_id_counter++;
    cur_block->instructions.push_back(inst);
    return SymbolValue(inst->type,inst->id);
}
IRValue IRBuilder::EmitCompare(CompareInstruction::CompareType predicate, IRValue left, IRValue right){
    auto inst = std::make_shared<CompareInstruction>(IRInstruction::ICmp);
    inst->type = left.type;
    inst->left = left;
    inst->right = right;
    inst->cmp_type = predicate;
    inst->id = symbol_id_counter++;
    cur_block->instructions.push_back(inst);
    return SymbolValue(std::make_shared<IRPrimaryType>(IRBaseType::I1),inst->id);
}
IRValue IRBuilder::EmitCall(SymbolPath path, std::shared_ptr<IRBaseType> type,
                           std::vector<IRValue> params, bool is_external){
    auto call = std::make_shared<CallInstruction>(IRInstruction::Call);
    call->name = std::move(path);
    call->params = std::move(params);
    call->return_type = type;
    call->is_external = is_external;
    cur_block->instructions.push_back(call);
    if(type->type == IRBaseType::Void) return {};
    call->id = symbol_id_counter++;
    return SymbolValue(type,call->id);
}
void IRBuilder::EmitCondition(IRValue condition, BlockID when_true, BlockID when_false){
    auto branch = std::make_shared<ConditionBranchInstruction>(IRInstruction::CondBr);
    branch->cond = condition;
    branch->true_block = when_true;
    branch->false_block = when_false;
    cur_block->instructions.push_back(branch);
}
void IRBuilder::ForEachElement(IRValue length, SemanticResult& result, const std::function<void(IRValue)>& body){
    auto head = NewBlock();
    auto next = NewBlock();
    auto exit = NewBlock();
    cur_function->basic_blocks.emplace(head->id,head);
    cur_function->basic_blocks.emplace(next->id,next);
    cur_function->basic_blocks.emplace(exit->id,exit);

    loop_stack.push_back({head->id,exit,{}});
    auto index_slot = AllocateSlot(length.type,result);
    StoreResult(Immediate(0),index_slot);
    EmitBranch(head->id);
    cur_block = head;
    auto index = LoadLocalValue(index_slot);
    EmitCondition(EmitCompare(CompareInstruction::Ult,index,length),next->id,exit->id);
    cur_block = next;
    body(index);
    StoreResult(EmitArithmetic(IRInstruction::Add,index,Immediate(1)),index_slot);
    EmitBranch(head->id);
    loop_stack.pop_back();
    cur_block = exit;
}
IRValue IRBuilder::NewBox(IRValue contents, std::shared_ptr<IRBaseType> box_type){
    auto box = EmitCall({"malloc"},box_type,{SizeOf(contents.type)},true);
    StoreResult(contents,Dereference(box));
    return box;
}
IRValue IRBuilder::VecField(IRValue vec, unsigned field, SemanticResult& result){
    auto element = static_cast<const IRVecType&>(*vec.type).element;
    std::shared_ptr<IRBaseType> type;
    if(field == 0) type = PointerTo(element);
    else type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
    return Project(vec,{Immediate(0),Immediate(field)},type,result);
}
IRValue IRBuilder::VecElement(IRValue vec, IRValue index, SemanticResult& result){
    auto data = Dereference(VecField(vec,0,result));
    return Project(data,{index},data.type,result);
}
IRValue IRBuilder::NewVec(std::shared_ptr<IRBaseType> type, SemanticResult& result){
    auto vec = AllocateSlot(type,result);
    auto data = VecField(vec,0,result);
    IRValue null_pointer{};
    null_pointer.is_imm = true;
    null_pointer.type = data.type;
    StoreResult(null_pointer,data);
    StoreResult(Immediate(0),VecField(vec,1,result));
    StoreResult(Immediate(0),VecField(vec,2,result));
    return vec;
}
void IRBuilder::PushVec(IRValue vec, IRValue value, SemanticResult& result){
    auto len_slot = VecField(vec,1,result);
    auto cap_slot = VecField(vec,2,result);
    auto length = LoadLocalValue(len_slot);
    auto capacity = LoadLocalValue(cap_slot);
    auto grow = NewBlock();
    auto append = NewBlock();
    cur_function->basic_blocks.emplace(grow->id,grow);
    cur_function->basic_blocks.emplace(append->id,append);
    EmitCondition(EmitCompare(CompareInstruction::Eq,length,capacity),grow->id,append->id);

    cur_block = grow;
    auto data = VecField(vec,0,result);
    auto new_capacity = EmitArithmetic(IRInstruction::Add,
        EmitArithmetic(IRInstruction::Mul,capacity,Immediate(2)),Immediate(1));
    auto bytes = EmitArithmetic(IRInstruction::Mul,new_capacity,SizeOf(value.type));
    auto buffer = EmitCall({"realloc"},data.type,{LoadLocalValue(data),bytes},true);
    StoreResult(buffer,data);
    StoreResult(new_capacity,cap_slot);
    EmitBranch(append->id);

    cur_block = append;
    StoreResult(value,VecElement(vec,length,result));
    StoreResult(EmitArithmetic(IRInstruction::Add,length,Immediate(1)),len_slot);
}
std::shared_ptr<IRBuilder::IRFunction> IRBuilder::GetValueHelper(const SymbolPath& path,
    const SemanticCheck::TypeInfo& type, SemanticResult& result, bool compare){
    if(auto found = functions.find(path); found != functions.end()) return found->second;

    auto value_type = GetIRType(type,result);
    auto function = std::make_shared<IRFunction>();
    function->params.emplace(0,value_type);
    if(compare) function->params.emplace(1,value_type);
    function->return_type = compare ? Immediate(0,IRBaseType::I1).type : value_type;
    // Register the signature before lowering recursive container fields.
    functions.emplace(path,function);

    auto previous_function = cur_function;
    auto previous_block = cur_block;
    auto previous_symbol_id = symbol_id_counter;
    auto previous_loops = std::move(loop_stack);
    auto previous_memory = std::move(memory);
    loop_stack.clear();
    memory.clear();

    cur_function = function;
    symbol_id_counter = function->params.size();
    cur_block = NewBlock();
    function->basic_blocks.emplace(0,cur_block);
    auto first = SymbolValue(value_type,0);
    IRValue value;
    if(compare){
        value = EqualContents(type,first,SymbolValue(value_type,1),result);
    }
    else{
        value = CloneContents(type,first,result);
    }
    auto ret = std::make_shared<ReturnInstruction>(IRInstruction::Ret);
    ret->return_value = LoadLocalValue(value);
    cur_block->instructions.push_back(ret);

    cur_function = previous_function;
    cur_block = previous_block;
    symbol_id_counter = previous_symbol_id;
    loop_stack = std::move(previous_loops);
    memory = std::move(previous_memory);
    return function;
}
IRValue IRBuilder::CloneValue(const SemanticCheck::TypeInfo& type, IRValue value, SemanticResult& result){
    using Kind = SemanticCheck::TypeInfo;
    if(type.kind == Kind::Struct || type.kind == Kind::Array || type.kind == Kind::Box || type.kind == Kind::Vec){
        SymbolPath path{"rx","clone",ValueTypeName(type)};
        auto helper = GetValueHelper(path,type,result,false);
        return EmitCall(path,helper->return_type,{LoadLocalValue(value)});
    }
    return LoadLocalValue(value);
}
IRValue IRBuilder::EqualValue(const SemanticCheck::TypeInfo& type, IRValue left, IRValue right, SemanticResult& result){
    using Kind = SemanticCheck::TypeInfo;
    if(type.kind == Kind::Ref){
        return EqualValue(*type.element,Dereference(left),Dereference(right),result);
    }
    if(type.kind == Kind::Struct || type.kind == Kind::Array || type.kind == Kind::Box || type.kind == Kind::Vec){
        SymbolPath path{"rx","eq",ValueTypeName(type)};
        auto helper = GetValueHelper(path,type,result,true);
        return EmitCall(path,helper->return_type,{LoadLocalValue(left),LoadLocalValue(right)});
    }
    if(type.kind == Kind::Unit) return Immediate(1,IRBaseType::I1);
    auto left_value = LoadLocalValue(left);
    auto right_value = LoadLocalValue(right);
    return EmitCompare(CompareInstruction::Eq,left_value,right_value);
}
IRValue IRBuilder::CloneContents(const SemanticCheck::TypeInfo& type, IRValue value, SemanticResult& result){
    using Kind = SemanticCheck::TypeInfo;
    if(type.kind == Kind::Box){
        auto contents = CloneValue(*type.element,Dereference(value),result);
        return NewBox(contents,value.type);
    }

    auto source = Materialize(value,result);
    if(type.kind == Kind::Vec){
        auto clone = NewVec(source.type,result);
        auto length = LoadLocalValue(VecField(source,1,result));
        ForEachElement(length,result,[&](IRValue index){
            auto contents = CloneValue(*type.element,VecElement(source,index,result),result);
            PushVec(clone,contents,result);
        });
        return clone;
    }

    auto clone = AllocateSlot(source.type,result);
    if(type.kind == Kind::Array){
        auto element = GetIRType(*type.element,result);
        ForEachElement(Immediate(type.length),result,[&](IRValue index){
            auto from = Project(source,{Immediate(0),index},element,result);
            auto contents = CloneValue(*type.element,from,result);
            StoreResult(contents,Project(clone,{Immediate(0),index},element,result));
        });
    }
    else{
        const auto& info = result.structs_table.at(type.name);
        for(unsigned i = 0; i < info.field_order.size(); ++i){
            const auto& field = *info.fields.at(info.field_order[i]);
            auto ir_field = GetIRType(field,result);
            auto from = Project(source,{Immediate(0),Immediate(i)},ir_field,result);
            auto contents = CloneValue(field,from,result);
            StoreResult(contents,Project(clone,{Immediate(0),Immediate(i)},ir_field,result));
        }
    }
    return clone;
}
IRValue IRBuilder::EqualContents(const SemanticCheck::TypeInfo& type, IRValue left, IRValue right, SemanticResult& result){
    using Kind = SemanticCheck::TypeInfo;
    if(type.kind == Kind::Box){
        return EqualValue(*type.element,Dereference(left),Dereference(right),result);
    }

    left = Materialize(left,result);
    right = Materialize(right,result);
    auto equal = Immediate(1,IRBaseType::I1);
    if(type.kind == Kind::Struct){
        const auto& info = result.structs_table.at(type.name);
        for(unsigned i = 0; i < info.field_order.size(); ++i){
            const auto& field = *info.fields.at(info.field_order[i]);
            auto ir_field = GetIRType(field,result);
            auto first = Project(left,{Immediate(0),Immediate(i)},ir_field,result);
            auto second = Project(right,{Immediate(0),Immediate(i)},ir_field,result);
            equal = EmitArithmetic(IRInstruction::And,equal,EqualValue(field,first,second,result));
        }
        return equal;
    }

    auto equal_slot = AllocateSlot(equal.type,result);
    auto length = Immediate(type.length);
    std::shared_ptr<IRBasicBlock> end;
    if(type.kind == Kind::Vec){
        length = LoadLocalValue(VecField(left,1,result));
        equal = EmitCompare(CompareInstruction::Eq,length,LoadLocalValue(VecField(right,1,result)));
        auto compare = NewBlock();
        end = NewBlock();
        cur_function->basic_blocks.emplace(compare->id,compare);
        cur_function->basic_blocks.emplace(end->id,end);
        StoreResult(equal,equal_slot);
        EmitCondition(equal,compare->id,end->id);
        cur_block = compare;
    }
    else{
        StoreResult(equal,equal_slot);
    }
    auto element = GetIRType(*type.element,result);
    ForEachElement(length,result,[&](IRValue index){
        auto first = type.kind == Kind::Vec ? VecElement(left,index,result)
                                          : Project(left,{Immediate(0),index},element,result);
        auto second = type.kind == Kind::Vec ? VecElement(right,index,result)
                                           : Project(right,{Immediate(0),index},element,result);
        auto same = EqualValue(*type.element,first,second,result);
        StoreResult(EmitArithmetic(IRInstruction::And,LoadLocalValue(equal_slot),same),equal_slot);
    });
    if(end){
        EmitBranch(end->id);
        cur_block = end;
    }
    return LoadLocalValue(equal_slot);
}
// Instructions
// 可以做左值的必须以ptr形式返回
IRValue IRBuilder::BuildInstructions(ASTNode* node,SemanticResult &result){
    if(node == nullptr) return IRValue();
    if(node->kind == UnitType) return IRValue();
    auto mask_shift_amount = [this](IRValue amount){
        return EmitArithmetic(IRInstruction::And,amount,Immediate(31));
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
        value = CoerceReference(value,result.expressions_table.at(let_stmt_node->expr),binding.type,result);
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
        if(unary->op == "!" || unary->op == "-"){
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            if(operand.type->type == IRBaseType::Ptr) operand = Dereference(operand);
            operand = LoadLocalValue(operand);
            if(unary->op == "-") return EmitArithmetic(IRInstruction::Sub,Immediate(0),operand);
            auto mask = operand.type->type == IRBaseType::I1 ? 1u : 0xffffffffu;
            return EmitArithmetic(IRInstruction::Xor,operand,Immediate(mask,operand.type->type));
        }
        else if(unary->op == "&" || unary->op == "&mut" || unary->op == "&&" || unary->op == "&&mut"){
            auto operand = BuildInstructions(unary->expr,result);
            if(BlockTerminated()) return {};
            if(operand.type && operand.type->type != IRBaseType::Void){
                auto slot = Materialize(operand,result);
                IRValue reference{};
                reference.type = GetIRType(result.expressions_table.at(node),result);
                reference.address = slot.address;
                if(unary->op == "&&" || unary->op == "&&mut"){
                    auto inner = reference;
                    inner.type = static_cast<const IRPointerType&>(*reference.type).element;
                    reference.address = Materialize(inner,result).address;
                }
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
                std::vector<std::string> const_name{};
                const_name.push_back(name);
                IRValue value;
                SemanticCheck::TypeInfo const_type = result.expressions_table[path_expr_node];
                if(const_type.kind == SemanticCheck::TypeInfo::I32 || SemanticCheck::TypeInfo::U32 
                || SemanticCheck::TypeInfo::Isize || SemanticCheck::TypeInfo::Usize || SemanticCheck::TypeInfo::Default){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
                    value.imm = constants[const_name]->value;
                }
                else if(const_type.kind == SemanticCheck::TypeInfo::Bool){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                    value.imm = constants[const_name]->value;
                }
                return value;
            }
        }
        else if(path_expr_node->segments.size() == 2){
            // 是结构体关联常量
            std::vector<std::string> method_const_name{};
            const auto& owner = path_expr_node->segments[0].first;
            method_const_name.push_back(owner == "Self" ? current_impl_type : owner);
            method_const_name.push_back(path_expr_node->segments[1].first);
            if(constants.find(method_const_name) != constants.end()){
                IRValue value;
                SemanticCheck::TypeInfo const_type = result.expressions_table[path_expr_node];
                if(const_type.kind == SemanticCheck::TypeInfo::I32 || SemanticCheck::TypeInfo::U32 
                || SemanticCheck::TypeInfo::Isize || SemanticCheck::TypeInfo::Usize || SemanticCheck::TypeInfo::Default){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I32);
                    value.imm = constants[method_const_name]->value;
                }
                else if(const_type.kind == SemanticCheck::TypeInfo::Bool){
                    value.is_imm = true;
                    value.type = std::make_shared<IRPrimaryType>(IRBaseType::I1);
                    value.imm = constants[method_const_name]->value;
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

                const auto& op = binary_expr_node->op[0];
                const auto& left_type = result.expressions_table.at(binary_expr_node->operands[0]);
                const auto& right_type = result.expressions_table.at(binary_expr_node->operands[1]);
                right = CoerceReference(right,right_type,left_type,result);
                if(op == "==" || op == "!="){
                    auto equal = EqualValue(left_type,left,right,result);
                    if(op == "!=") return EmitArithmetic(IRInstruction::Xor,equal,Immediate(1,IRBaseType::I1));
                    return equal;
                }
                auto scalar_type = &left_type;
                while(scalar_type->kind == SemanticCheck::TypeInfo::Ref || scalar_type->kind == SemanticCheck::TypeInfo::Box){
                    left = LoadLocalValue(Dereference(left));
                    right = LoadLocalValue(Dereference(right));
                    scalar_type = scalar_type->element;
                }
                auto cmp_inst = std::make_shared<CompareInstruction>(IRInstruction::ICmp);
                cmp_inst->type = left.type;
                cmp_inst->left = left;
                cmp_inst->right = right;
                const auto kind = scalar_type->kind;
                const bool is_unsigned = kind == SemanticCheck::TypeInfo::U32 ||
                                         kind == SemanticCheck::TypeInfo::Usize ||
                                         kind == SemanticCheck::TypeInfo::Bool;
                if(op == "<") cmp_inst->cmp_type = is_unsigned ? CompareInstruction::Ult : CompareInstruction::Slt;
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
                auto scalar_operand = [&](ASTNode* expr){
                    auto value = BuildInstructions(expr,result);
                    if(BlockTerminated()) return IRValue{};
                    if(value.type->type == IRBaseType::Ptr) value = Dereference(value);
                    return LoadLocalValue(value);
                };
                IRValue left = scalar_operand(binary_expr_node->operands[0]);
                if(BlockTerminated()) return {};
                auto type_it = result.expressions_table.find(node);
                const bool is_unsigned = type_it != result.expressions_table.end() &&
                    (type_it->second.kind == SemanticCheck::TypeInfo::U32 ||
                     type_it->second.kind == SemanticCheck::TypeInfo::Usize);
                size_t num_of_operand = binary_expr_node->operands.size();
                for(int i = 1; i < num_of_operand; i++){
                    IRValue right = scalar_operand(binary_expr_node->operands[i]);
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
        const auto& full_path = result.calls_table.at(call_ptr);
        if(auto func = functions.find(full_path); func != functions.end()){
            const auto& signature = full_path.size() == 1 ? result.functions_table.at(full_path[0])
                : *result.structs_table.at(full_path[0]).methods.at(full_path[1]);
            std::vector<IRValue> arguments;
            for(auto arg_node : call_ptr->args){
                IRValue value = BuildInstructions(arg_node,result);
                if(BlockTerminated()) return {};
                const auto& expected = *signature.params[arguments.size()].second->type;
                value = CoerceReference(value,result.expressions_table.at(arg_node),expected,result);
                arguments.push_back(LoadLocalValue(value));
            }
            return EmitCall(full_path,func->second->return_type,std::move(arguments));
        }
        if(full_path.size() == 2){
            const auto& owner = full_path[0];
            const auto& name = full_path[1];
            const auto& type = result.expressions_table.at(node);
            if(owner == "Box" && name == "new"){
                auto value = BuildInstructions(call_ptr->args[0],result);
                if(BlockTerminated()) return {};
                return NewBox(LoadLocalValue(value),GetIRType(type,result));
            }
            if(owner == "Vec" && name == "new"){
                return NewVec(GetIRType(type,result),result);
            }

            auto structure = result.structs_table.find(owner);
            const bool derived_clone = structure != result.structs_table.end() &&
                structure->second.derived.count(SemanticCheck::Clone) &&
                !structure->second.methods.count("clone");
            if(name == "clone" && (owner == "Box" || owner == "Vec" || derived_clone)){
                auto borrowed = BuildInstructions(call_ptr->args[0],result);
                if(BlockTerminated()) return {};
                return CloneValue(type,Dereference(borrowed),result);
            }
            if(owner == "Vec" && (name == "len" || name == "push")){
                auto vec = BuildInstructions(call_ptr->args[0],result);
                if(BlockTerminated()) return {};
                vec = Dereference(vec);
                if(name == "len") return LoadLocalValue(VecField(vec,1,result));
                auto value = BuildInstructions(call_ptr->args[1],result);
                if(BlockTerminated()) return {};
                PushVec(vec,LoadLocalValue(value),result);
                return {};
            }
        }
    }
    else if(node->kind == MethodCallExpr){
        // p.f()
        auto methodcall_node = static_cast<MethodCallExprNode*>(node);
        const auto& type = result.expressions_table.at(methodcall_node->receiver);
        auto receiver_value = BuildInstructions(methodcall_node->receiver,result);
        if(BlockTerminated()) return {};
        const auto& method = methodcall_node->name.first;
        if(method == "clone"){
            const auto& clone_type = result.expressions_table.at(node);
            if(type.kind == SemanticCheck::TypeInfo::Ref && ValueTypeName(type) != ValueTypeName(clone_type)){
                receiver_value = Dereference(receiver_value);
            }
            return CloneValue(clone_type,receiver_value,result);
        }

        auto* target = &type;
        while(target->kind == SemanticCheck::TypeInfo::Ref || target->kind == SemanticCheck::TypeInfo::Box)
            target = target->element;
        if(target->kind == SemanticCheck::TypeInfo::Array && method == "len"){
            return Immediate(target->length);
        }
        if(target->kind == SemanticCheck::TypeInfo::Vec){
            while(receiver_value.type->type == IRBaseType::Ptr) receiver_value = Dereference(receiver_value);
            auto vec = Materialize(receiver_value,result);
            if(method == "len") return LoadLocalValue(VecField(vec,1,result));
            if(method == "is_empty"){
                return EmitCompare(CompareInstruction::Eq,LoadLocalValue(VecField(vec,1,result)),Immediate(0));
            }
            auto argument = BuildInstructions(methodcall_node->args[0],result);
            if(BlockTerminated()) return {};
            argument = LoadLocalValue(argument);
            if(method == "push"){
                PushVec(vec,argument,result);
                return {};
            }
            auto removed = LoadLocalValue(VecElement(vec,argument,result));
            auto len_slot = VecField(vec,1,result);
            auto new_len = EmitArithmetic(IRInstruction::Sub,LoadLocalValue(len_slot),Immediate(1));
            auto count = EmitArithmetic(IRInstruction::Sub,new_len,argument);
            ForEachElement(count,result,[&](IRValue offset){
                auto index = EmitArithmetic(IRInstruction::Add,argument,offset);
                auto next = EmitArithmetic(IRInstruction::Add,index,Immediate(1));
                auto item = LoadLocalValue(VecElement(vec,next,result));
                StoreResult(item,VecElement(vec,index,result));
            });
            StoreResult(new_len,len_slot);
            return removed;
        }
        if(target->kind == SemanticCheck::TypeInfo::Struct){
            SymbolPath method_name{target->name,method};
            const auto& signature = *result.structs_table.at(target->name).methods.at(method);
            const auto& self_type = *signature.params.front().second->type;
            while(receiver_value.type->type == IRBaseType::Ptr) receiver_value = Dereference(receiver_value);
            if(self_type.kind == SemanticCheck::TypeInfo::Ref){
                receiver_value = Materialize(receiver_value,result);
                receiver_value.type = GetIRType(self_type,result);
                receiver_value.is_ptr = false;
            }
            std::vector<IRValue> arguments{LoadLocalValue(receiver_value)};
            for(auto arg : methodcall_node->args){
                IRValue arg_value = BuildInstructions(arg,result);
                if(BlockTerminated()) return {};
                const auto& expected = *signature.params[arguments.size()].second->type;
                arg_value = CoerceReference(arg_value,result.expressions_table.at(arg),expected,result);
                arguments.push_back(LoadLocalValue(arg_value));
            }
            return EmitCall(method_name,functions.at(method_name)->return_type,std::move(arguments));
        }
    }
    else if(node->kind == FieldExpr){
        // p.x
        auto field_node = static_cast<FieldExprNode*>(node);
        IRValue receiver = BuildInstructions(field_node->receiver,result);
        if(BlockTerminated()) return {};
        while(receiver.type->type == IRBaseType::Ptr) receiver = Dereference(receiver);
        receiver = Materialize(receiver,result);
        const auto& struct_name = static_cast<const IRStructType&>(*receiver.type).name;
        const auto& fields = result.structs_table.at(struct_name).field_order;
        const auto field = std::find(fields.begin(),fields.end(),field_node->name);
        return Project(receiver,{Immediate(0),Immediate(field - fields.begin())},
                       GetIRType(result.expressions_table.at(node),result),result);
    }
    else if(node->kind == IndexExpr){
        auto index_node = static_cast<IndexExprNode*>(node);
        auto base = BuildInstructions(index_node->base,result);
        if(BlockTerminated()) return {};
        while(base.type->type == IRBaseType::Ptr) base = Dereference(base);
        if(base.type->type == IRBaseType::Array || base.type->type == IRBaseType::Vec){
            base = Materialize(base,result);
            auto index = BuildInstructions(index_node->index,result);
            if(BlockTerminated()) return {};
            index = LoadLocalValue(index);
            if(base.type->type == IRBaseType::Vec) return VecElement(base,index,result);
            auto element = static_cast<const IRArrayType&>(*base.type).element;
            return Project(base,{Immediate(0),index},element,result);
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
long long IRBuilder::GetConstValue(SemanticCheck::ConstantInfo& info,SemanticResult& result){
    if(info.path_value.size() != 0){
        if(info.path_value.size() == 1){
            if(info.path_neg) return (-1) * GetConstValue(result.constants_table[info.path_value[0]],result);
            else return GetConstValue(result.constants_table[info.path_value[0]],result);
        }
        if(info.path_value.size() == 2){
            if(info.path_neg) return (-1) * GetConstValue(*result.structs_table[info.path_value[0]].consts[info.path_value[1]],result);
            else return GetConstValue(*result.structs_table[info.path_value[0]].consts[info.path_value[1]],result);
        }
    }
    if(info.type->kind == SemanticCheck::TypeInfo::Bool){
        return info.bool_value;
    }
    return info.int_value;
}
