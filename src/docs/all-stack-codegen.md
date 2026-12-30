# 全栈槽 RV32IM 后端实现方案

目标是从仓库现有 IR 直接生成 REIMU 可执行的 RV32IM 汇编，并通过全部官方 codegen 用例。每个需要保存的 IR 值都占用一个固定栈槽。寄存器只用于单条 IR 指令内部的计算和调用接口。每条 IR 指令结束时，后续指令需要的结果都已写回栈槽，因此分支、循环、递归和跨调用存活的值都可以用同一套规则处理。

`IRBuilder` 已把短路、循环、方法、`Box`、`Vec`、`Clone` 和相等比较降成基本指令、普通函数和辅助函数。后端的输入是这些 IR，输出是汇编。仓库现有的 LLVM 路径已在 REIMU 上通过 60 个官方 codegen 用例和 115 次运行检查，可作为正确性基线。[IR 构建](../IR.cpp) · [IR 指令参考](ir-instruction-reference.md) · [现有测试配置](../../config.mk)

## 1. 每个函数扫描两遍

第一遍计算完整栈帧。将 `ComputeStackSize()` 扩成 `BuildFrameLayout()`，返回帧大小、出参区大小、保存项偏移和全部槽位映射。扫描 `IRFunction::params` 及其所有基本块。`IRBuilder::memory` 是构建当前函数时使用的临时表，布局应从各函数的指令收集信息。[Codegen 接口](../Codegen.h) · [IR 数据结构](../IR.h)

| IR 中的定义 | 栈帧中的内容 |
| --- | --- |
| `Alloca` 定义的 `SlotID` | 对象本身，使用对象类型的大小和对齐 |
| `Getelementptr` 定义的 `target` | 4 字节，存放计算出来的地址 |
| 参数、`Load`、算术、`ICmp`、`ZExt`、有返回值的 `Call` 所定义的 `SymbolID` | 对应的标量、指针或完整聚合值。比较结果用 `I1`，扩展结果用 `I32` |
| 按值传入的聚合参数 | 每个参数额外留 4 字节，暂存入口收到的源地址 |
| 返回聚合值的函数 | 4 字节，保存调用方传入的结果地址 |
| 每个函数 | 4 字节，保存 `ra` |
| 函数内所有调用 | 按各调用的实际传参字数计算栈参数字节数，取最大值作为共用出参区 |

用两张表记录位置。两个 ID 类型在 C++ 中都取 `uint32_t`，查表时应保留各自的语义。

```text
slots[SlotID]     → { offset, kind: object | address }
symbols[SymbolID] → { offset, type }
```

从新 `sp` 的偏移 0 开始放置出参区，然后依照各项对齐要求放对象、值槽和保存项，最后将帧大小向上对齐到 16 字节。布局完成后，每个偏移保持固定。用这张表替代 `remain_stack_size`。

```text
较低地址
当前 sp + 0           出参区
                      局部对象、GEP 地址槽、参数与 SSA 值槽
                      聚合入参地址、隐藏结果地址、保存的 ra
                      对齐填充
当前 sp + frameSize   调用者传进来的第一个栈参数（若有）
较高地址
```

第二遍发射序言、各基本块和共享尾声。序言一次性下移 `sp`、保存 `ra`、保存入口参数，然后跳到入口块。函数执行期间保持 `sp` 固定。尾声按记录的偏移恢复 `ra`，还原 `sp` 并执行 `ret`。将 `BuildInstruction()` 改为向当前块追加指令的 `EmitInstruction(inst, block, frame)`，支持每条 IR 发射零条、一条或多条汇编。[现有 Codegen 框架](../Codegen.cpp)

## 2. 统一类型布局和大偏移处理

实现一个 `layoutOf(type)`，计算类型的字节大小、对齐、数组元素步长和结构体字段偏移。栈帧、GEP、`IRValue::size_of`、聚合复制和堆分配共用它。

| 类型 | 布局 |
| --- | --- |
| `I1`、`I8` | 大小和对齐均为 1。布尔值在内存中保持 `0` 或 `1` |
| `I32`、`Ptr` | 大小和对齐均为 4。引用和 `Box<T>` 的指针值均占一个字 |
| `Array` | 元素步长是元素大小按元素对齐向上取整，数组大小是元素步长乘以长度 |
| `Struct` | 依 `IRStruct::fields` 的声明顺序排列。每个字段按自身对齐放置，结构体大小按最大字段对齐向上取整 |
| `Vec` | `data`、`len`、`cap` 的偏移依次为 0、4、8，大小 12，对齐 4 |
| `Void` | 无结果槽 |

例如 `{ bool, i32 }` 的字段偏移是 0 和 4，总大小是 8。递归结构体经过 `Ptr` 时，布局计算在该层使用固定的 4 字节。大小为 0 的聚合跳过字节复制。若保留一个可取地址的物理槽，分配空间时可让它占至少 1 字节，类型的逻辑大小和 GEP 步长仍使用 `layoutOf` 的结果。[IR 类型定义](../IRType.h) · [结构体定义](../IR.h) · [LLVM 路径中的 Vec 布局](../IRPrint.cpp)

保留 `t0–t5` 处理单条 IR 内的操作数和结果，`t6` 专门处理大偏移，`a0–a7` 用于传参和返回。发射带偏移的地址和访存时，先检查立即数是否在 `[-2048, 2047]`。超出范围就先计算地址，再用偏移 0 的访存指令。调整 `sp` 也走同一规则。例如读取栈槽 `4096(sp)`。

```asm
li t6, 4096
add t6, sp, t6
lw t0, 0(t6)
```

这套规则适用于对象、SSA 值、`ra` 和入参与出参。官方大栈帧用例里的 `[i32; 4096]` 单独就占 16 KiB。[大栈帧用例](../../tests/official/codegen/comprehensive-large-frame/acc-large-frame-live-values.rx)

## 3. 实现地址、标量和聚合操作

### 求地址

`emitAddress(IRAddress, rd)` 按地址来源选择一条路径。

| 地址来源 | 发射逻辑 |
| --- | --- |
| `IRAddress::Slot` 指向 `Alloca` 槽 | 将 `sp + offset` 放进 `rd` |
| `IRAddress::Slot` 指向 GEP 槽 | 用 `lw` 取出槽中已经计算好的地址 |
| `IRAddress::Symbol` | 用 `lw` 从符号槽读取指针值 |

例如局部变量 `p: &mut i32` 的 `Alloca` 槽中保存引用值。求 `p` 的变量地址时计算槽位地址，读取 `p` 时得到引用值，访问 `*p` 时再对该引用值指向的位置读写。[操作数和地址表示](../IRInstruction.h) · [IR 中的解引用和投影](../IR.cpp)

### 读取标量

`emitScalar(IRValue, rd)` 将标量或指针值装入指定寄存器。

- 立即数用 `li` 保留 32 位位模式，空指针用 0，`size_of` 由 `layoutOf` 计算后作为立即数。
- 普通符号从对应栈槽读取。字节类型用 `lbu`，32 位整数和指针用 `lw`。
- `is_ptr` 表示操作数仍是待读取的位置。先调用 `emitAddress`，再按值的类型从该地址读取。
- 携带 `address` 且 `is_ptr == false` 的地址操作数直接产生指针值，例如 `&x`。

### 复制聚合值

`emitAggregateAddress(value, rd)` 为聚合值提供可复制的源地址。聚合符号的地址是自己的值槽地址，位置操作数的地址通过 `emitAddress` 获得。统一用 `emitCopy(dst, src, type)` 发射一次 `memmove(dst, src, layoutOf(type).size)`，允许源和目标重叠。调用时分别用 `a0`、`a1`、`a2` 传入目标地址、源地址和字节数。

聚合 `Load` 在执行到该指令时就把对象复制进结果槽，保留当时的值。这样，先读取 `s` 再修改 `s.x`，已读出的聚合值仍保留原来的字段。聚合 `Store` 则将值复制到目标地址。引用字段和拥有型容器的表示按 IR 原样复制。深克隆与逐字段比较由现有 IR 辅助函数实现。所有 `memmove` 都按普通调用处理，调用后的操作从栈槽重新取值。[REIMU 支持的 libc 函数](../../vendor/REIMU/docs/support.md)

## 4. 翻译全部 IR 指令

| IR 指令 | 发射规则 |
| --- | --- |
| `Alloca` | 对象已在第一遍占好空间，发射零条指令 |
| `Load` | 求源地址。标量按类型读取并写进结果槽，聚合复制进结果槽 |
| `Store` | 求源值和目标地址。标量用 `sb/sw` 写入，聚合使用 `emitCopy` |
| `Getelementptr` | 从 `start` 取基地址。第一个索引按基类型步长计算偏移，后续索引按数组元素步长或结构体字段偏移推进，最后将地址写入 `target` 槽 |
| `Add/Sub/Mul/And/Or/Xor` | 读取两个操作数，发射对应 RV32IM 运算，写回结果槽 |
| `Sdiv/Udiv/Srem/Urem` | 分别发射 `div/divu/rem/remu`，写回结果槽 |
| `Shl/Lshr/Ashr` | 分别发射 `sll/srl/sra`，写回结果槽 |
| `ICmp` | `Eq/Neq` 可用 `xor` 加 `seqz/snez`。关系比较用 `slt/sltu`，按谓词交换操作数或对结果异或 1，最后写出 `0/1` |
| `ZExt` | 读取已经规整为 `0/1` 的布尔值，用 `sw` 写入 32 位结果槽 |
| `Br` | 显式跳往目标块 |
| `CondBr` | 读取条件，分别跳往真、假路径。可先条件跳到附近的中转标签，再用无条件跳转到两个目标块 |
| `Call`、`Ret` | 按下节的约定传参和处理结果。所有 `Ret` 跳到统一尾声 |
| `Unknown` | 报出含函数和基本块的 codegen 错误 |

例如 `[i32; 8]` 的 GEP 索引 `[0, i]` 产生 `base + i * 4`，而 `{ bool, i32 }` 的索引 `[0, 1]` 产生 `base + 4`。在 Vec 数据指针上做 GEP 时，IR 也会直接给出 `[i]`，第一个索引同样按基类型步长处理。

块之间显式跳转后，打印顺序可以固定为按 ID 排序。获取入口时用 `basic_blocks.at(0)->id`，打印普通块标签时也用块自身的 `id`。入口在 map 中的键是 0，但实际 ID 可能受形参数量影响。为函数、基本块、尾声和中转标签统一生成全局唯一的汇编名字。大块里的条件分支用附近中转标签，远距离无条件跳转可使用 REIMU 支持的 `tail label`。在 IR 控制流边上，临时寄存器的值已经写回。[`IRBuilder` 的入口块约定](../IR.cpp) · [REIMU 指令支持](../../vendor/REIMU/docs/support.md)

## 5. 实现内部调用约定

编译器自己生成的函数使用一个简单约定。标量和指针各传一个 32 位字，按值传入的聚合传一个源地址，聚合返回在最前面插入一个隐藏结果地址。外部 libc 调用使用 RV32 的标准调用约定。按 `SymbolID` 升序恢复现有 IR 的形参顺序。

1. **调用方。** 前八个字放 `a0–a7`，后续字依次写到出参区的 `0(sp)`、`4(sp)` 等位置。非聚合参数从立即数或栈槽取值，聚合参数使用已经求值的聚合槽地址。返回聚合时，将当前调用指令结果槽的地址作为第一个字，其余参数顺延。发射 `call` 后，立刻把标量返回值从 `a0` 写入结果槽。
2. **被调用方。** 设自己的帧长为 `F`，下移 `sp` 后，第九个传参字位于 `F(sp)`，第十个在 `F + 4(sp)`。先保存所有寄存器实参、栈实参和隐藏结果地址。再用 `memmove` 将按值聚合参数从暂存的源地址复制到本帧的参数值槽，之后进入函数体。先收齐参数可避免第一次复制调用覆盖尚未保存的参数寄存器。
3. **返回。** 标量装进 `a0`。聚合从返回值槽复制到隐藏指针指向的位置。空返回直接跳尾声。尾声恢复 `ra` 和 `sp` 后执行 `ret`。

例如 `fn edit(p: Packet, n: i32) -> Packet` 收到 `a0 = &result`、`a1 = &p_value`、`a2 = n`。它修改本帧内的 `p` 副本，并将结果写入调用方的 `result` 槽。若某个返回聚合的函数有八个显式形参，第八个显式形参就是第九个传参字，应通过栈传入。递归和 IR 生成的辅助函数走相同的规则。[聚合传参用例](../../tests/official/codegen/aggregate-arguments-and-reference-fields/acc-by-value-aggregates-remain-independent-across-calls-and-entire-array-assignment.rx) · [调用与递归用例](../../tests/official/codegen/calls-recursion-and-abi/acc-external-i-o-calls-and-internal-calling-conventions-preserve-live-state.rx)

## 6. 输出汇编并接入测试入口

在汇编指令层补齐 RV32M 指令以及所需的 `li`、`la`、`call`、`j`、`tail`、`ret` 等输出。每类指令使用各自的操作数格式。栈调整和访存的有符号偏移按有符号值打印。接着实现 `PrintAssemblyCode()`，输出模块数据、函数标签、序言、基本块和尾声。[汇编指令输出](../AssemblyInstruction.cpp)

- 使用 `.rodata` 放置 `"%d"` 和 `"%d\n"`，复用 LLVM 路径的 I/O 约定。`get_i32` 清零一个局部 `i32` 槽并调用 `scanf`，然后返回该槽的值。`print_i32` 和 `println_i32` 用相应格式调用 `printf`。[LLVM 路径的 I/O 包装](../IRPrint.cpp)
- 导出 REIMU 查找的 `main` 包装函数。它保存返回地址、调用独立命名的源码 `main`，然后返回 0。源码内显式调用 `main` 时，仍解析到源码函数。
- `CallInstruction::is_external` 指向实际 libc 名称，例如 `malloc` 和 `realloc`。自身生成的函数使用带前缀、可区分完整符号路径的名字，避免和 libc 或块标签冲突。
- 接上 `rx --emit-asm <source> -o <output.s>`，沿用现有的语义检查和 `BuildIR`。汇编生成成功后再写入目标文件。语义检查入口和 `--emit-llvm` 可继续用来跑回归和对照输出。[命令行入口](../main.cpp)

## 7. 实现顺序与验收

| 顺序 | 实现内容 | 先验证的官方主题 |
| --- | --- | --- |
| 1 | 栈帧布局、汇编输出、入口和 I/O、标量运算 | `builtin-io`、`integer-arithmetic`、`casts-and-literals`、`shifts` |
| 2 | 基本块分支、标量调用、递归与栈参数 | `boolean-and-short-circuit`、`loops-and-jumps`、`source-main-calls`、`live-state-calls` |
| 3 | GEP、聚合复制、聚合参数和返回、大栈帧 | `arrays`、`structs-and-fields`、`references-and-mutability`、`calls-recursion-and-abi`、`aggregate-arguments-and-reference-fields`、`comprehensive-large-frame` |
| 4 | `malloc/realloc`、容器和自动生成的辅助函数 | `box-and-moves`、`vec-operations`、`nested-containers`、`copy-clone-and-equality`、`recursive-traits`、`runtime-value-merges` |

新增 `--emit-asm` 后，可以用命令行覆盖 `CODEGEN`，先跑选定主题，再跑完整回归。

```sh
make test FILTER=official:codegen:integer-arithmetic \
  'CODEGEN=./target/build/rx --emit-asm {source} -o {output}'

make test FILTER=official:semantic,official:codegen \
  'CODEGEN=./target/build/rx --emit-asm {source} -o {output}'
```

以全部官方语义用例符合预期、60 个 codegen 用例的 115 次运行输出逐字节匹配为验收标准。单个用例失败时，从测试日志里的汇编开始，依次检查入口与跳转目标、实参位置、栈槽偏移和访存宽度。涉及聚合值时，再检查复制发生在读取时还是写入时，以及调用方和被调用方是否使用同一套布局。
