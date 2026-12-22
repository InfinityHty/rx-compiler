# Rx Compiler IR 指令参考

Rx 编译器完成语义检查后，由 `IRBuilder::BuildIR` 把 AST 降低为函数、基本块和内部指令，再由 `IRBuilder::PrintIR` 输出面向 RV32 的 LLVM IR。`IRInstruction::OpType` 有 **23 个可输出的操作码**。其中 `Br` 和 `CondBr` 对应 LLVM `br` 的两种写法，`Unknown` 是枚举占位，传给打印器会报错。[指令定义](../IRInstruction.h) · [生成逻辑](../IR.cpp) · [打印逻辑](../IRPrint.cpp)

## 读懂操作数

| 形式 | 含义 |
| --- | --- |
| `%vN` | 函数参数或 SSA 结果。类型可以是整数、布尔、聚合值或 `ptr`。 |
| `%pN` | `alloca` 分配的地址，或 `getelementptr` 算出的地址。内部用 `IRAddress::Slot` 表示。通过指针 SSA 值访问内存时，内部用 `IRAddress::Symbol`，打印为 `%vN`。 |
| `bN:` / `%bN` | 基本块的定义 / 跳转目标。入口块在内部按键 `0` 存储，文本标签由该块的 `id` 决定，例如 `b3:`。 |
| `0`、`42`、`null` | 可以直接用作操作数的立即数。布尔值打印为 `i1 0` 或 `i1 1`，源码里的标量 `const` 也会展开为立即数。 |

`IRValue::is_ptr` 表示该对象携带一个可访问的**位置**，读取该位置的内容时会生成 `load`。一个引用本身也是值，类型为 `ptr`，例如 `&mut a[i]` 直接使用元素地址。若这个引用被存入局部槽，之后通过它读元素时，先 `load ptr` 取出引用，再通过该地址 `load` 元素。少数仍以位置形式保留的 `store` 源操作数和 `CondBr` 条件，由打印器在使用处补发 `load`，结果名形如 `%emit.load.0`。

`i32`、`u32`、`isize`、`usize` 都降低为 LLVM `i32`，有符号和无符号的区别由具体操作码或比较谓词体现。`bool` 对应 `i1`，引用和 `Box<T>` 对应 `ptr`，数组用 `[N x T]`，结构体用 `%struct.Name`，`Vec<T>` 用 `%rx.vec = type { ptr, i32, i32 }`。Unit 函数返回 `void`。`i8` 也在类型打印器中定义，模块的 I/O 格式字符串使用 `i8` 数组。[类型定义](../IRType.h)

## 算术、位运算与移位

这 13 种操作共用 `ArithmeticInstruction`，文本形如 `%vN = add i32 %vA, %vB`。标量运算先按源码求值顺序取得操作数。同一优先级的二元运算按左结合生成。

| 内部操作码 | LLVM 指令 | Rx 用法与语义 |
| --- | --- | --- |
| `Add` | `add` | `+`、`+=`，加法。 |
| `Sub` | `sub` | `-`、`-=`，减法。一元 `-x` 用 `sub i32 0, x`。 |
| `Mul` | `mul` | `*`、`*=`，乘法。 |
| `Sdiv` | `sdiv` | `i32` / `isize` 的 `/`、`/=`，向零截断的有符号除法。 |
| `Udiv` | `udiv` | `u32` / `usize` 的 `/`、`/=`，无符号除法。 |
| `Srem` | `srem` | `i32` / `isize` 的 `%`、`%=`，有符号余数。 |
| `Urem` | `urem` | `u32` / `usize` 的 `%`、`%=`，无符号余数。 |
| `And` | `and` | `&`、`&=`，按位与。也用于生成移位量掩码。 |
| `Or` | `or` | `\|`、`\|=`，按位或。 |
| `Xor` | `xor` | `^`、`^=`，按位异或。`!x` 对布尔值异或 `i1 1`，对整数异或 `i32 -1`。 |
| `Shl` | `shl` | `<<`、`<<=`，左移。 |
| `Lshr` | `lshr` | `u32` / `usize` 的 `>>`、`>>=`，逻辑右移，高位补零。 |
| `Ashr` | `ashr` | `i32` / `isize` 的 `>>`、`>>=`，算术右移，高位补符号位。 |

- `add`、`sub`、`mul` 直接使用 32 位结果，打印时不附加 `nsw` 或 `nuw`。`and`、`or`、`xor` 也可作用于 `i1`，布尔 `&`、`|`、`^` 会求值两侧。
- 三种移位都先生成 `and i32 <count>, 31`，取移位量的低 5 位。普通移位与复合赋值使用相同规则。
- `=` 先求右侧的值，再求左侧地址，然后 `store`。`op=` 同样先求右侧，再求一次左侧地址，按 `load → 运算 → store` 读改写同一位置。

## 比较与转换

| 内部操作码 / 类 | LLVM 文本 | 含义 |
| --- | --- | --- |
| `ICmp` / `CompareInstruction` | `%vN = icmp <pred> T <lhs>, <rhs>` | 比较两个 `T` 类型的操作数。指令内的 `type` 记录 `T`，结果固定为 `i1`。 |
| `ZExt` / `ZeroExtendInstruction` | `%vN = zext i1 <value> to i32` | `bool as i32/u32/isize/usize`，将 `false` / `true` 扩展为 `0` / `1`。 |

| Rx 比较 | 等值或有符号谓词 | 无符号谓词 |
| --- | --- | --- |
| `==` | `Eq` → `eq` | 同左 |
| `!=` 对应的 LLVM 谓词 | `Neq` → `ne` | 同左 |
| `<` | `Slt` → `slt` | `Ult` → `ult` |
| `<=` | `Sle` → `sle` | `Ule` → `ule` |
| `>` | `Sgt` → `sgt` | `Ugt` → `ugt` |
| `>=` | `Sge` → `sge` | `Uge` → `uge` |

- 有序比较对 `i32` / `isize` 选有符号谓词，对 `u32` / `usize` / `bool` 选无符号谓词。引用和 `Box` 操作数可先解引用，再按被比较的标量类型选谓词。
- 打印器支持 `icmp ne`。当前 Rx `!=` 实际走 `EqualValue` 得到相等结果，再用 `xor i1 <equal>, 1` 取反。标量相等使用 `icmp eq`，引用按所指内容比较，结构体、数组、`Box`、`Vec` 可调用编译器生成的 `@rx.eq.*` 辅助函数。
- 四种 32 位整数互转时沿用原来的 32 位位模式，直接复用操作数。后续除法、右移和比较根据转换后的 Rx 类型选择指令。

## 内存与地址

| 内部操作码 / 类 | LLVM 文本 | 常见生成场景 |
| --- | --- | --- |
| `Alloca` / `AllocateInstruction` | `%pN = alloca T` | 为局部绑定、可变参数、聚合字面量、取地址的临时值或表达式结果分配栈槽。构建器在循环上下文中遇到的 `alloca` 放入函数入口块，供迭代复用。 |
| `Load` / `LoadInstruction` | `%vN = load T, ptr <addr>` | 读取局部变量、字段、元素或解引用目标，也可以读取完整的数组、结构体或 Vec 描述符。 |
| `Store` / `StoreInstruction` | `store T <value>, ptr <addr>` | 初始化、赋值、写字段或元素、向结果槽写入合流值。整值复制也可用聚合类型的 `load` 和 `store`。 |
| `Getelementptr` / `GetElementPointerInstruction` | `%pN = getelementptr T, ptr <base>, i32 <i0>, …` | 按类型 `T` 的布局计算地址，用于字段、数组元素和 Vec 元素。实际读写由后续 `load` 或 `store` 完成。 |

`getelementptr` 的索引取决于基址指向的类型。

| 访问目标 | 地址计算示例 | 索引解释 |
| --- | --- | --- |
| 结构体字段 | `getelementptr %struct.Point, ptr %p0, i32 0, i32 1` | 第一个 `0` 留在当前结构体，第二个是按声明顺序从零开始的字段编号。 |
| 固定数组元素 | `getelementptr [4 x i32], ptr %p0, i32 0, i32 %v1` | 第一个 `0` 留在当前数组，第二个是元素下标，可为立即数或 SSA 值。 |
| Vec 元素 | `getelementptr i32, ptr %v2, i32 %v1` | `%v2` 是从 Vec 的 `data` 字段取出的缓冲区地址，单个下标直接以元素类型为步长。Vec 描述符的 `data`、`len`、`capacity` 字段编号依次为 `0`、`1`、`2`。 |

结构体字面量和数组列表用 `alloca → getelementptr → store` 逐项初始化。`[value; N]` 先取得一次 `value`，再把同一结果写入各元素。

## 控制流与调用

| 内部操作码 / 类 | LLVM 文本 | 常见生成场景 |
| --- | --- | --- |
| `Br` / `BranchInstruction` | `br label %bN` | 无条件跳到下一块，例如循环回边、`break`、`continue`、进入合流块。 |
| `CondBr` / `ConditionBranchInstruction` | `br i1 <cond>, label %bT, label %bF` | 条件为真跳第一个目标，为假跳第二个目标，用于 `if`、`while`、短路和容器内部条件。 |
| `Ret` / `ReturnInstruction` | `ret T <value>` 或 `ret void` | 显式 `return`，或函数体末尾的隐式返回。 |
| `Call` / `CallInstruction` | `%vN = call T @f(T1 <arg1>, …)` 或 `call void @f(…)` | 直接调用函数、关联函数、方法、I/O 包装函数或辅助函数。只有非 `void` 调用产出 SSA 结果。 |

`Br`、`CondBr` 和 `Ret` 是基本块终结指令。构建器遇到终结指令后停止在当前块生成后续语句，打印器检查每个块都以终结指令收尾。

| Rx 模式 | 指令组合 |
| --- | --- |
| 有值的 `if/else` | `CondBr` 选择分支。仍可到达合流块的分支把值 `store` 到同一个结果槽，再 `Br` 到合流块。标量和 Vec 结果在合流处 `load`，数组和结构体可以继续以槽地址供后续访问。 |
| `a && b` / `a \|\| b` | 先给 `i1` 结果槽写入短路值，分别为 `false` 和 `true`。`&&` 只在左侧为真时求右侧，`\|\|` 只在左侧为假时求右侧。走到右侧时写回其结果，合流后 `load`。 |
| `while` | 跳到条件块，由 `CondBr` 进入循环体或出口。循环体正常结束和 `continue` 都跳回条件块。 |
| `loop`、`break value` | 循环体的回边和 `continue` 均指向循环体入口。`break` 可在跳到出口前写入结果槽，未生成 `break` 的 `loop` 不登记退出块。嵌套循环的 `break` / `continue` 使用最内层循环的目标。 |
| `obj.method(args)` | 先根据语义签名调整接收者的解引用或借用，把接收者作为第一个实参，随后从左到右求其余实参。用户定义的方法通过 `call @Type.method(...)` 调用。 |
| `Box::new`、`Vec` 操作 | `Box::new` 调用 `malloc` 后 `store` 内容。`Vec::new` 初始化描述符。`push` 先检查长度是否等于容量，按需调用 `realloc` 扩容，再定位并写入元素。`remove` 用循环搬移后续元素。 |
| 对聚合值或容器执行 `clone` / `==` | 编译器按需生成 `@rx.clone.*` / `@rx.eq.*` 辅助函数，再通过 `call` 使用。函数体复用字段或元素寻址、读写、比较与循环指令。 |

模块还包含 I/O 包装函数 `@get_i32`、`@print_i32`、`@println_i32`，以及调用 `@rx_user_main` 的入口 `@main`，由打印器直接写出。分配内存时出现的 `ptrtoint (ptr getelementptr (T, ptr null, i32 1) to i32)` 是计算 `sizeof(T)` 的 LLVM 常量表达式，作为操作数内嵌在指令里。

## 从 Rx 源码查看实际输出

将下面的代码保存为 `ir-example.rx`。

```rust
fn shift_if(n: i32, count: i32, enabled: bool) -> i32 {
    if enabled && n < 0 {
        n >> count
    } else {
        (n == 0) as i32
    }
}

fn main() {
    let mut a = [7, 11];
    let p = &mut a[1];
    *p += shift_if(-8, 33, true);
    println_i32(a[1]);
}
```

在仓库根目录用构建好的编译器导出 LLVM IR。

```sh
./target/build/rx --emit-llvm ir-example.rx -o /tmp/ir-example.ll
```

下面是 `shift_if` 的输出。`%p2` 保存短路结果，只有进入 `b5` 才会比较 `n < 0`。`%p3` 保存 `if` 的两个分支结果，`b9` 读出并返回。`main` 中传入的移位量 `33` 经掩码后变成 `1`。

```llvm
define i32 @shift_if(i32 %v0, i32 %v1, i1 %v2) {
b3:
  %p2 = alloca i1
  store i1 0, ptr %p2
  br i1 %v2, label %b5, label %b4
b4:
  %v7 = load i1, ptr %p2
  %p3 = alloca i32
  br i1 %v7, label %b8, label %b10
b5:
  %v6 = icmp slt i32 %v0, 0
  store i1 %v6, ptr %p2
  br label %b4
b8:
  %v11 = and i32 %v1, 31
  %v12 = ashr i32 %v0, %v11
  store i32 %v12, ptr %p3
  br label %b9
b9:
  %v15 = load i32, ptr %p3
  ret i32 %v15
b10:
  %v13 = icmp eq i32 %v0, 0
  %v14 = zext i1 %v13 to i32
  store i32 %v14, ptr %p3
  br label %b9
}
```

在 `@rx_user_main` 中，`getelementptr` 取得 `a[1]` 的地址并存入 `p` 的槽 `%p1`。处理 `*p += …` 时，先调用 `shift_if` 取得右侧结果，再从 `%p1` 读取引用，通过它读取和更新同一个元素。

```llvm
  %p7 = getelementptr [2 x i32], ptr %p0, i32 0, i32 1
  %p1 = alloca ptr
  store ptr %p7, ptr %p1
  %v2 = sub i32 0, 8
  %v3 = call i32 @shift_if(i32 %v2, i32 33, i1 1)
  %v4 = load ptr, ptr %p1
  %v5 = load i32, ptr %v4
  %v6 = add i32 %v5, %v3
  store i32 %v6, ptr %v4
```

官方用例可按模式查看。[整数运算](../../tests/official/codegen/integer-arithmetic/manifest.json) · [移位](../../tests/official/codegen/shifts/manifest.json) · [类型转换](../../tests/official/codegen/casts-and-literals/manifest.json) · [复合赋值](../../tests/official/codegen/compound-assignment/manifest.json) · [短路](../../tests/official/codegen/boolean-and-short-circuit/manifest.json) · [循环与跳转](../../tests/official/codegen/loops-and-jumps/manifest.json) · [结果合流](../../tests/official/codegen/runtime-value-merges/manifest.json) · [结构体字段](../../tests/official/codegen/structs-and-fields/manifest.json) · [数组](../../tests/official/codegen/arrays/manifest.json) · [引用](../../tests/official/codegen/references-and-mutability/manifest.json) · [函数调用](../../tests/official/codegen/calls-recursion-and-abi/manifest.json) · [Vec](../../tests/official/codegen/vec-operations/manifest.json) · [Clone 与相等比较](../../tests/official/codegen/copy-clone-and-equality/manifest.json)
