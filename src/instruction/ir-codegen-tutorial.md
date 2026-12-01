# 从现有 IR 框架走到全部 codegen 用例

本文以当前仓库的 `src/IR.h`、`src/IRInstruction.h`、`src/IRType.h`、`src/IR.cpp`、`src/IRPrint.cpp`、`src/Semantic.h`、`src/AST.h` 和官方测试为准。它是后续实现教程，不代表下文所列接口已经存在。本文只规划实现；不要求一次重写现有架构。

## 1. 验收目标与现状

官方 `tests/official/codegen/` 当前有 **38 个主题、60 个程序**。测试器对每个程序调用 `config.mk` 的 `CODEGEN`，要求它生成 `{output}` 汇编；随后用 REIMU 执行，对每组输入逐字节比较标准输出。`config.mk` 已接通：

```text
Rx 源码 → AST → SemanticResult → 仓库内 IR → .ll
                                            ↓ clang -S -x ir
                                        RV32IM 汇编 → REIMU → stdout 比对
```

运行 `make test FILTER=official:semantic` 只能检查接受/拒绝和进程稳定性。`clang` 接受 `.ll` 只能检查 IR 语法、类型和部分结构约束。**以 REIMU 的运行结果为 codegen 正确性的最终判据。**

当前已经实现了单基本块内的部分整数运算、局部 `let`、普通函数调用、返回、基础 I/O 桥接和 LLVM IR 文本输出。下表是后续工作真正要突破的边界：

| 当前位置 | 已有能力 | 通过全部 codegen 所缺能力 |
| --- | --- | --- |
| `IRBuilder::BuildBasicBlocks` | 一个入口块和返回 | `if`、`while`、`loop`、`break`、`continue`、短路、合流 |
| `IRValue` | 立即数、SSA 名、局部槽三种标志 | 明确区分“值”“存储位置”“控制流终止”，支持任意投影地址 |
| `BuildInstructions` | 部分算术、直接调用、局部读写 | 单目/转换、普通与复合赋值、数组/结构体、引用、方法、内建容器 |
| `SemanticResult` | 表达式类型、`let`、普通调用、全局表 | 路径身份、方法目标、投影、使用位置的隐式调整、所有权动作 |
| `IRPrint` | 标量指令和 `ret`，固定 I/O 包装 | 分支、GEP、内存操作、聚合值、堆分配、运行时辅助函数 |
| `GetIRType` | i32/i1、指针、数组、名义结构体 | `Vec<T>` 布局、可装载的完整类型、所有权元信息 |

**不要**通过删除未支持的表达式、补一个默认零值或无条件输出 `ret` 来追求通过率。这会让 `clang` 接受错误程序。`--emit-llvm` 模式应保持“未实现则明确失败”，并逐项缩小失败范围。

## 2. 先稳定 IR 的核心约定

### 2.1 值、位置与终止必须分开

现在 `IRValue::is_ptr` 主要表示“局部槽的地址”，而 `IRPointerType` 表示 `&T` 或 `Box<T>` 的运行时指针；这两个概念不同。实现字段、下标和解引用前，应把 lowering 的返回结果约定为三类（名称可自定）：

```cpp
struct RValue { Type type; Operand operand; }; // 可直接用作 LLVM 操作数
struct Place  { Type type; Operand address; }; // 指向 T 的存储地址
struct Diverged {};                            // 已 ret/br，后续没有普通值
using Lowered = variant<RValue, Place, Diverged>;

Place  emitPlace(ASTNode* expression); // 赋值目标、&、&mut、字段、下标
RValue emitValue(ASTNode* expression); // 需要时从 Place 加载或复制/移动
Flow   emitStatement(ASTNode* statement);
```

例如局部变量 `x: &mut i32` 有一个保存“引用值”的槽：`x` 作为变量位置是该槽的地址，加载后才得到指向 `i32` 的指针；`*x` 的位置则是加载出来的指针。这样 `*p = 3`、`s.field` 和 `v[i]` 都能走统一的 `emitPlace → store` 路径。保留当前 `IRValue` 作为底层操作数也可以，关键是不要再用一个布尔标志同时表达这两层地址。

### 2.2 基本块与控制流不变量

每个基本块恰好有一个终结指令：`br`、条件 `br` 或 `ret`；终结后不能追加指令。表达式的子树可能更换当前块，故 `emitValue(ifExpr)` 不能假定仍在调用前的块。开始时可让需要合流的值存入入口块 `alloca` 的结果槽，在合流块 `load`；正确后再考虑 `phi` 优化。`alloca` 集中在入口块，避免循环里重复分配。

实现前建议给 IR 增加校验：块非空且有终结、每个分支目标存在、每个 SSA 定义唯一且先于使用、`load/store` 的类型一致、函数实参与签名一致、`void/Never` 不作为普通值。打印 `.ll` 前运行校验，再让 `clang` 做第二层验证。

### 2.3 类型与 RV32 布局

- `i32/u32/isize/usize` 的运行时位宽均为 32；“有符号”仍必须保留在操作选择中：`sdiv/udiv`、`srem/urem`、`icmp slt/ult`、`ashr/lshr`。
- `bool` 的计算值可用 `i1`。数组和结构体字段的存储大小、对齐交给同一套 LLVM 类型布局；字段地址用声明顺序的 `getelementptr`，不要用 `unordered_map` 的遍历顺序，也不要把结构体 padding 当作可比较数据。
- `()` 是 `void` 返回或无值表达式；`Never` 表示控制流已终止，不能退化为 `void` 操作数。
- `&T`、`&mut T` 和 `Box<T>` 都可在 LLVM 层表示为 `ptr`，但 IR 仍须保留“借用、拥有、是否需要 drop”的语义。
- 数组类型为 `[N x T]`。结构体用名义类型 `%struct.S`，在模块中只定义一次字段布局；这也终止 `Box<Node>` 的递归展开。
- 为 `Vec<T>` 选定并始终使用同一表示，例如 `{ptr data, i32 len, i32 cap}`。成员函数、参数、返回和字段的布局必须一致。

### 2.4 语义结果要交付“已经决定的动作”

当前 `SemanticResult` 的 `expressions_table` 回答类型，`bindings_table` 回答部分 `let` 槽，`calls_table` 只记录普通调用路径。它们不足以单独还原全部语义决策。按功能逐步补充以下**已解析结果**，而非让 IR 重新运行 `CanCoerce` 或方法查找：

| 结果 | 用于 |
| --- | --- |
| 每个 `PathExprNode*` 的目标：局部/参数/全局常量/关联常量/函数等，附稳定身份 | 遮蔽、同名项目、常量路径 |
| 每个调用的确切函数或内建操作、形参类型、`self` 传法 | 普通调用、关联函数、方法、`Vec` API |
| 字段的结构体身份与声明序号；下标的容器与元素类型 | `getelementptr` 地址计算 |
| 使用位置上的整数定型、解引用、重借用、`&mut T → &T` 等调整序列 | 参数、赋值、`if`/`loop` 合流、引用宽化 |
| 复制/移动/克隆/析构决策和临时值寿命 | `Box/Vec`、聚合值、覆盖赋值、借用临时量 |

先补真正需要的记录，不必一次迁移全部 `SemanticCheck`。当前快照中的 `TypeInfo::element`、函数参数与返回类型仍含裸指针；`checker` 在 `main.cpp` 中活到 IR 结束，所以现在可以使用，但若要让 IR 独立于 checker 存活，应把类型树及签名改成有所有权的深拷贝或不可变共享类型。`ASTNode*` 作键的前提是 AST 在整个 lowering 期间存活。

## 3. 按依赖顺序实施

每完成一个阶段，先写一个 `tests/custom/` 小例子，再运行表中官方主题。遇到失败先保留该程序生成的 `.ll` 和汇编，定位是 semantic 交接、IR 构造、LLVM 文本、运行时，还是行为错误。

### 阶段 A：修正标量和求值顺序

1. 统一处理 `AssignExpr/BinaryExpr/CastExpr/UnaryExpr` 的单子包装层。`BlockExprNode::return_expression` 可能是表示 `()` 的 `UnitTypeNode`。
2. 字面量在**使用位置**确定 `Default` 整数的目标类型；整数到整数的 cast 在 RV32 上保留 32 位位模式；`bool → i32` 使用 `zext`。补齐负号、逻辑非与按位运算。
3. 加减乘不附 `nsw/nuw`，否则溢出优化可能改变测试行为。除法、余数、比较使用操作数的 signedness；`>>` 对有符号数用 `ashr`，无符号用 `lshr`。移位量先做 `& 31`，再发射移位。
4. 比较和布尔按位 `& | ^` 对两侧都求值。逻辑 `&& ||` 留给阶段 C 做短路控制流。
5. 普通函数调用按源码顺序求实参；返回值按签名处理。`main` 的源码身份与 REIMU 的 `@main` 入口包装保持分离，源码内递归调用要指向源码函数。

**验收：** `builtin-io`、`integer-arithmetic`、`casts-and-literals`、`shifts`。分别用负数、无符号高位、移位量 32/33、带副作用的调用做小用例。当前 `IRPrint.cpp` 把唯一的 `Shr` 固定打印为 `lshr`，必须在这里修正有符号右移。

### 阶段 B：名字、常量、作用域和调用 ABI

1. `let` 初始化式先求值，再把新绑定加入作用域；进入/离开每个块都推入/弹出作用域。遮蔽必须分配新槽，旧槽可继续被此前创建的引用指向。
2. 将全局及关联常量路径解析为已确定的常量值。`constants` 当前只保存类型；还需保存数值、布尔值及递归解析后的关联常量。
3. 遍历 `ImplItemNode::associatedItems`，给每个方法稳定符号名，如 `S$method`，将 `self` 展开为显式第一个参数。普通函数、关联函数和内建操作要分流。
4. LLVM 函数签名与调用参数严格相同。把递归、多参数和保持活动值的压力交给 clang 的 RV32 后端；不要在自有 IR 中错误复用 SSA 编号或槽编号。

**验收：** `constants-and-paths`、`names-and-shadowing`、`expected-types`、`lifetimes-and-use`、`source-main-calls`、`calls-recursion-and-abi`、`live-state-calls`。其中 12 参数和 32 个活动标量用于发现调用 ABI 与值保存问题。

### 阶段 C：控制流与结果合流

推荐先实现 `emitBlock`，再按以下顺序：

```text
if：条件块 → then/else 块 → merge 块
while：cond 块 → body 块 → cond 块；false → exit 块
loop：body 块 → body 块；break → exit 块
&&/||：左侧条件分支 → 必要时求右侧 → merge
```

`if` 与带值 `loop` 的结果可先放进结果槽；分支若 `return/break/continue`，它不向合流块提供值。维护循环栈 `{break_target, continue_target, result_slot, cleanup_depth}`：`while` 的 `continue` 回到条件块，`loop` 的 `continue` 回到循环体入口，`break value` 写结果后跳到对应退出块。对语义已检查过但运行时不可达的代码，仍需保证打印的 LLVM 块合法。

**验收：** `blocks-if-and-never`、`boolean-and-short-circuit`、`loops-and-jumps`、`loop-state-merges`。`runtime-value-merges` 还依赖引用与拥有型聚合值，应在阶段 E/F 后回测。

### 阶段 D：聚合类型与任意位置

1. 实现 `emitPlace` 的局部、`*ref`、`*box`、`struct.field`、`array[index]`、`vec[index]`。多级投影始终沿已有地址计算，基表达式只求值一次。
2. 结构体字段**按源码写出的顺序求初始化式**，按**声明顺序计算布局偏移**。例如 `S { y: mark(1), x: mark(2) }` 先打印 1 再打印 2，但 `x` 的字段序号仍取 `field_order`。
3. 数组字面量逐元素求值；`[expr; N]` 只执行一次 `expr`，再依 Copy 规则复制。`N=1` 时无需额外 Copy。`array.len()` 可直接产生常量。
4. 聚合值赋值和传参须保持值语义：Copy 类型独立复制；`Box/Vec` 的移动转移所有权。可先用入口槽和 typed `load/store` 或 `memcpy` 实现，再优化为 SSA 聚合值。
5. `bool` 字段与 padding 通过 LLVM 类型/`getelementptr` 保证布局；结构体比较必须逐字段，不能对含 padding 的整块内存调用 `memcmp`。

**验收：** `arrays`、`structs-and-fields`、`aggregate-arguments-and-reference-fields`。`comprehensive-large-frame` 用于检查大数组与大量活动局部量。

### 阶段 E：引用、方法与求值副作用

1. 在 `emitPlace` 基础上实现 `&`、`&mut`、多层解引用、引用字段、数组/Vec 下标借用。`&mut T → &T` 是指针值调整，不是重新读取目标；`&Box<S>` 到字段访问则需要按语义给出的步骤逐层解引用。
2. 方法调用先解析接收者实际类型、目标方法和隐式借用/解引用，再对实参做调整。`self` 的传法可能是按值、`&self` 或 `&mut self`。
3. 临时值必须活到所有使用它的借用结束；`make_array()[i]`、`&mut make_record().data[0]`、`make().add(2)` 的基表达式不可重复执行。
4. **普通赋值右侧先求值**，再计算左侧位置；左侧计算一次。`*dest(&mut x) = mark(10)` 可直接检查顺序。复合赋值还需读取旧值、计算并写回同一位置；所有整数及布尔复合运算符都应覆盖。
5. 计算分支结果的引用公共类型时，在每条入边执行对应的 `&mut → &` 或重借用调整；不能等合流后只改类型标签。

**验收：** `references-and-mutability`、`scalar-reference-operators`、`reference-coercions`、`reference-lub`、`methods-and-self`、`compound-assignment`、`evaluation-order-and-temporaries`。`runtime-value-merges` 在此阶段开始测试，待阶段 F 完成后全部通过。

### 阶段 F：Box、Vec、移动、clone、eq 与清理

先写下运行时布局及所有权规则，再实现 API：

- `Box<T>`：用 REIMU 提供的 `malloc/free` 分配/释放 T 的存储；`new` 把实参求值一次并放入堆内。移动后原位置不可再析构；从 `*box` 移出非 Copy 值后要跟踪该位置已失效。
- `Vec<T>`：统一 `data/len/cap` 布局。`new`、`len`、`is_empty`、`push`、`remove` 必须覆盖；增长时重新分配并移动元素，`remove` 返回被移出的元素、其余元素向前移动并减少长度。测试使用不具备 Clone/Copy 的元素，所以这些 API 不能隐式克隆。
- 派生 `Clone` 和 `PartialEq/Eq`：按类型生成或实例化辅助函数。结构体/数组逐字段、逐元素处理；`Box` 比较/克隆其内容，`Vec` 比较有效长度内元素并深克隆。比较引用时遵循语义确定的目标值比较规则，不比较地址；忽略结构体 padding。
- 所有权清理：对作用域正常结束、`return`、`break`、`continue`、覆盖赋值分别生成应执行的 drop。为拥有型槽维护“已初始化/已移动”状态；部分移动和后续重新初始化按字段或元素粒度更新。借用值本身不拥有目标。
- 若 LLVM IR 中调用 `malloc/free/memmove`，要核对 REIMU 的 libc 支持与 RV32 ABI。不要照搬参考 Rust 运行时的符号名；当前编译器已在 `IRPrint.cpp` 内定义基础 I/O 包装，容器辅助函数还需自行生成或接入运行时。

**验收：** `box-and-moves`、`vec-operations`、`vec-index-mutability`、`nested-containers`、`copy-clone-and-equality`、`trait-dispatch-and-reference-equality`、`recursive-traits`、`runtime-value-merges`。

### 阶段 G：综合程序与压力

最后处理 `comprehensive-quicksort`、`comprehensive-shortest-path`、`comprehensive-stack-machine`、`comprehensive-owned-tree`、`comprehensive-large-frame`。这些程序组合了前述特性，适合发现跨函数布局、递归、堆所有权、循环状态和大栈帧的交互错误。优化应在正确性通过后做；不要为通过运行时间测试改变可观察的求值顺序或溢出行为。

## 4. 官方主题覆盖索引

下表将当前 **38 个 codegen 主题全部列出**；某主题可能依赖后续阶段，首次运行失败可记录为依赖项，不应通过特殊匹配测试文件名实现。

| 首次重点阶段 | 官方主题 |
| --- | --- |
| A | `builtin-io`、`integer-arithmetic`、`casts-and-literals`、`shifts` |
| B | `constants-and-paths`、`names-and-shadowing`、`expected-types`、`lifetimes-and-use`、`source-main-calls`、`calls-recursion-and-abi`、`live-state-calls` |
| C | `blocks-if-and-never`、`boolean-and-short-circuit`、`loops-and-jumps`、`loop-state-merges` |
| D | `arrays`、`structs-and-fields`、`aggregate-arguments-and-reference-fields` |
| E | `references-and-mutability`、`scalar-reference-operators`、`reference-coercions`、`reference-lub`、`methods-and-self`、`compound-assignment`、`evaluation-order-and-temporaries` |
| F | `box-and-moves`、`vec-operations`、`vec-index-mutability`、`nested-containers`、`copy-clone-and-equality`、`trait-dispatch-and-reference-equality`、`recursive-traits`、`runtime-value-merges` |
| G | `comprehensive-quicksort`、`comprehensive-shortest-path`、`comprehensive-stack-machine`、`comprehensive-owned-tree`、`comprehensive-large-frame` |

## 5. 每个阶段怎样验证

在仓库根目录运行：

```sh
# 单个主题；例如先验证标量和短路
make test FILTER=official:codegen:integer-arithmetic
make test FILTER=official:codegen:boolean-and-short-circuit

# 观察所有用例的名称，便于精确定位
make test FILTER=official:codegen VERBOSE=true

# 最终回归：semantic 接受/拒绝 + 全部 codegen
make test FILTER=official:semantic,official:codegen
```

测试器把每次编译的命令、stdout、stderr、`{output}.ll` 和汇编保存在输出的 `logs: target/tests/run-...` 目录中。定位一个失败时依次问：

1. 编译器是否以 `codegen: ...` 报“尚未支持”？对应缺失的 AST 节点、语义交接或类型是什么？
2. `.ll` 是否由 clang 接受？若否，检查 SSA 名、操作数类型、函数签名、块终结和布局。
3. REIMU 是否能汇编/运行？若否，检查 clang 目标参数、运行时符号和模拟器支持的指令/`libc`。
4. 输出是否与 `.out` 一致？若否，优先检查求值顺序、signedness、短路、地址计算、Copy/Move/Clone、控制流合流。
5. 修复后跑最小自定义用例、对应官方主题，再跑已完成主题的回归；最终以全部 60 个 codegen 程序及其所有 `io` 组合通过为准。

手工检查一份 LLVM IR：

```sh
./target/build/rx --emit-llvm path/to/case.rx -o /tmp/case.ll
clang -S -x ir /tmp/case.ll -o /tmp/case.s \
  --target=riscv32-unknown-none-elf -march=rv32im -mabi=ilp32 \
  -mllvm -riscv-no-aliases
python3 scripts/strip_asm_debug.py /tmp/case.s
```

`clang` 成功不是行为证明；每个新功能至少准备一个有可观察输出的 `tests/custom/` 用例，再交给 REIMU 与 `.out` 比较。先确认简单功能，再扩展到多次输入、边界值和组合特性。

## 6. 完成判据

- 所有 `official:semantic` 用例仍按预期接受/拒绝，且无崩溃。
- 所有 38 个 `official:codegen` 主题中的 60 个程序均成功生成汇编；所有 `io` 组合的输出逐字节一致。
- `--emit-llvm` 对未实现功能明确失败，对已实现功能生成可由 clang 验证且可由 REIMU 正确执行的模块。
- 结构体布局、数组长度、引用投影、所有权、方法派发和运行时辅助函数在整个编译链上使用同一套类型与符号约定。
- 通过最终回归后，再把相同链路应用于 `official:optimization`；优化用例同样要求运行正确，并额外观察周期数。
