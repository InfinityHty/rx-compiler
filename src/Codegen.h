#pragma once
#include "AssemblyInstruction.h"
#include "IR.h"
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

class Codegen{
public:
    void BuildAssemblyCode(IRBuilder &ir);
    void PrintAssemblyCode(std::ostream &out);

private:
    struct AssemblyBlock;
    struct AssemblyFunction {
        std::shared_ptr<AssemblyBlock> prologue;
        std::map<BlockID, std::shared_ptr<AssemblyBlock>> blocks;
        std::shared_ptr<AssemblyBlock> epilogue;
    };
    struct AssemblyBlock {
        std::string label;
        std::vector<std::shared_ptr<AssemblyBaseInstruction>> instructions;

        void Arithmetic(AssemblyBaseInstruction::OpType op, RegName dst, RegName lhs = zero,
                        RegName rhs = zero, uint32_t imm = 0);
        void AddOffset(RegName dst, RegName base, uint32_t offset);
        void Load(RegName dst, RegName base, uint32_t offset, IRBaseType::Type type);
        void Store(RegName src, RegName base, uint32_t offset, IRBaseType::Type type);
        void Control(AssemblyBaseInstruction::OpType op, const std::string& label = "",
                     RegName rs1 = zero);
        void Copy(uint32_t size);
    };

    struct TypeLayout {
        uint32_t size;
        uint32_t alignment;
    };
    struct AssemblyStruct{
        int num = 0;
        uint32_t total_size; // 对齐后的最终大小
        uint32_t alignment_unit; // 以多少字节为粒度对齐
        std::vector<uint32_t> separate_size; // 每个元素分别的大小
        std::vector<uint32_t> offset; // 对齐后相对于起始位置的偏移量
    };
    struct AddressSlot {
        uint32_t offset;
        bool holds_address;
    };
    struct MemoryLocation {
        RegName base;
        uint32_t offset;
    };
    struct ParameterSlot {
        uint32_t offset;
        std::optional<uint32_t> source_address;
        const IRBaseType* type;
    };
    struct FrameLayout {
        uint32_t size;
        std::optional<uint32_t> result_address;
        std::unordered_map<SlotID, AddressSlot> slots;
        std::unordered_map<SymbolID, uint32_t> symbols;
        std::vector<ParameterSlot> params;
    };

    std::map<std::string, std::shared_ptr<AssemblyFunction>> functions;
    std::unordered_map<std::string,std::shared_ptr<AssemblyStruct>> structs;

    static std::string EncodeLabel(const SymbolPath& func_name); // 给函数名统一编码
    static std::string IntToString(BlockID id);
    static std::string BlockLabel(const std::string& function, BlockID id); // 给函数内的块名统一编码
    // 登记结构体对齐的大小
    TypeLayout GetLayout(const IRBaseType &type, const IRBuilder &ir);
    const AssemblyStruct &MakeAligned(const std::string &name, const IRBuilder &ir);
    //
    FrameLayout BuildFrameLayout(const IRBuilder::IRFunction& function, const IRBuilder& ir);
    // 一个函数最前面和最后面的内容
    std::shared_ptr<AssemblyBlock> BuildPrologue(const FrameLayout& frame, const IRBuilder& ir);
    std::shared_ptr<AssemblyBlock> BuildEpilogue(const FrameLayout& frame);
    // 每个函数里的IR指令转汇编指令
    void BuildInstruction(const IRInstruction& inst, AssemblyBlock& block, const FrameLayout& frame,
                          const IRBuilder& ir, const std::string& function, BlockID block_id);
    MemoryLocation ResolveAddress(const IRAddress& address, RegName scratch,
                                  AssemblyBlock& block, const FrameLayout& frame);
    void EmitAddress(const IRAddress& address, RegName dst, AssemblyBlock& block, const FrameLayout& frame);
    void EmitScalar(const IRValue& value, RegName dst, AssemblyBlock& block,
                    const FrameLayout& frame, const IRBuilder& ir);
    void EmitAggregateAddress(const IRValue& value, RegName dst, AssemblyBlock& block,
                              const FrameLayout& frame);
    void EmitElementAddress(const GetElementPointerInstruction& inst, AssemblyBlock& block,
                            const FrameLayout& frame, const IRBuilder& ir);
    void EmitCall(const CallInstruction& inst, AssemblyBlock& block, const FrameLayout& frame,
                  const IRBuilder& ir);
};
