# minicc 项目总览与演进路线图

本文档用于记录 `minicc` 在完成字节码编译器与栈式虚拟机（v0.3.0）后的现状总览与后续演进规划。

---

## 一、当前目录结构（v0.3.0）

```text
minicc/
├── CMakeLists.txt                     # CMake 构建配置：minicc_core 静态库 + minicc CLI + CTest
├── CMakePresets.json                  # 跨平台 CMake 预设（Ninja + Debug + compile_commands.json）
├── .clangd                            # 静态分析规则（UnusedIncludes: Strict, clang-tidy）
├── README.md                          # 项目说明、构建命令与 CLI 示例
├── ROADMAP.md                         # 本文档
├── examples/
│   ├── fibonacci.c                    # 递归斐波那契示例
│   ├── mixed_math.c                   # 混合 int/float 计算与控制流示例
│   └── primes.c                       # Phase 4.1 综合示例（for/break/continue/%/++/bool/void/多参 print）
├── include/minicc/
│   ├── detail/
│   │   ├── runtime_ops.h              # 共享运行时算术、溢出、类型转换与诊断工具
│   │   └── utils.h                    # 内部共享工具（Overloaded、TransparentStringHash）
│   ├── ast.h                          # 强类型 AST 节点（声明/语句/表达式，含行/列号）与 format_ast()
│   ├── bytecode.h                     # 字节码指令集、模块结构与反汇编接口
│   ├── compiler.h                     # AST → 字节码编译器接口
│   ├── diagnostic.h                   # DiagnosticKind(Lexical/Syntactical/Semantic/Runtime)、Diagnostic 与格式化接口
│   ├── token.h                        # TokenType (enum class)、Token（含行列号与解析后 int_value）
│   ├── lexer.h                        # LexResult、Lexer（std::string_view 无状态扫描，追踪行/列号）
│   ├── parser.h                       # ParseResult、Parser（递归下降 + Pratt 解析并产出 AST）
│   ├── sema.h                         # TypeKind、SymbolTable、SemaResult、SemanticAnalyzer（语义分析）
│   ├── interpreter.h                  # Value、InterpreterOptions、RunResult、Interpreter（树遍历解释器）
│   └── vm.h                           # VirtualMachine（栈式字节码虚拟机）
├── src/
│   ├── ast.cpp
│   ├── bytecode.cpp
│   ├── compiler.cpp
│   ├── diagnostic.cpp
│   ├── token.cpp
│   ├── lexer.cpp
│   ├── parser.cpp
│   ├── sema.cpp
│   ├── interpreter.cpp
│   ├── vm.cpp
│   └── main.cpp                       # CLI 入口（支持 --tokens / --ast / --dump-ast / --check / --run / --disasm / --vm / --print-result）
└── tests/
    └── minicc_tests.cpp               # 单元测试（分 lexer / parser / sema / interpreter / vm / errors 六组接入 CTest）
```

### 当前能力边界
- **词法层**：已支持关键字（`struct`、`if`、`else`、`while`、`for`、`break`、`continue`、`return`、`true`、`false`）、类型（`int`、`float`、`bool`、`void`）、标识符、十/八/十六进制整数、浮点数（含科学计数法）、只读字符串字面量（支持 `\n`/`\t`/`\r`/`\\`/`\"`/`\0` 转义及未闭合/裸换行/非法转义检查）、算术/`%`/前后缀 `++`/`--`/复合赋值（`+=` `-=` `*=` `/=` `%=`）/逻辑/6 个细化关系运算符（`Equal`/`NotEqual`/`Less`/`LessEqual`/`Greater`/`GreaterEqual`）、界符与 `//`、`/* */` 注释。
- **语法与 AST 层（Phase 1 + 4.1 完成）**：递归下降 + Pratt 解析器，产出强类型 AST（含 `ForStmt`、`BreakStmt`、`ContinueStmt`、复合赋值 `AssignExpr`、前/后缀 `UnaryExpr`、`bool`/`string` 字面量等），支持完整运算符优先级与结合性（后缀 `++`/`--` 高于前缀一元，复合赋值与 `=` 同级右结合）、悬空 `else`、嵌套块、形参/实参、逗号多变量声明、块内声明语句混排及语法错误恢复。
- **语义分析层（Phase 2 + 4.1 完成）**：全链路 1-based 列号追踪与 `at line L, col C` 统一诊断格式；`SymbolTable` 支持全局/函数/块级/`for` 语句独立词法作用域与遮蔽；两遍 `SemanticAnalyzer` 预注册函数签名与内置多参 `print(...)`；支持 `bool → int → float` 隐式宽化、目标 `bool` 真值转换、禁止 `float → int` 隐式窄化、`void` 仅作返回类型与无值约束、`%` 仅整型、`++`/`--` 仅数值左值、循环深度校验与 `Error` 占位类型防级联误报。
- **解释执行层与工程收尾（Phase 3 + 4.1 完成）**：树遍历解释器 `Interpreter`（`Value` 支持 `void`/`int`/`float`/`bool`/`string`，`ControlFlow` 支持 `Normal`/`Return`/`Break`/`Continue`/`Error`），支持 `for`（含 `continue` 先执行 `step`）、算术/取模/复合赋值/自增自减/关系/短路逻辑运算、整数溢出（含 `INT64_MIN % -1` 与 `++`/`--`）与除零检测、函数递归与相互递归、`void` 函数隐式正常返回、多参 `print(...)`（空格分隔、末尾换行，通过 `std::ostream*` 注入）、`main()` C99 隐式返回 `0` 及调用深度/执行步数保护。

- **字节码编译器与栈式虚拟机（Phase 5 完成）**：与 `Interpreter` 共享 `detail/runtime_ops.h`，提供 34 条紧凑字节码指令、模块级常量池去重、两遍编译与全局 `<init>` 入口、局部变量帧槽位分配与块级复用、短路逻辑与循环 `break`/`continue` 跳转回填、`disassemble()` 反汇编、栈式 `VirtualMachine`（完整对齐除零、64 位溢出、`main()` 隐式返回、非 `void` 缺少 `return`、调用深度与步数保护），以及 `minicc_vm` 差分对拍测试。

### 常用构建与验证命令
```bash
# 配置与编译
cmake --preset default
cmake --build build/default

# 运行单元测试
ctest --test-dir build/default --output-on-failure

# 运行主程序（stdin 或文件；支持 --tokens / --ast / --dump-ast / --check / --run / --disasm / --vm / --print-result）
./build/default/minicc --tokens examples/fibonacci.c
./build/default/minicc --ast examples/fibonacci.c
./build/default/minicc --check examples/mixed_math.c
./build/default/minicc --run examples/fibonacci.c
./build/default/minicc --run --print-result examples/fibonacci.c
./build/default/minicc --disasm examples/primes.c
./build/default/minicc --vm --print-result examples/fibonacci.c
```

---

## 二、演进路线图

### Phase 1：语法扩展与强类型 AST（已完成）
目标是把词法分析器里**已经切出来的 Token** 真正用起来，并产出适合语义分析和解释器消费的 AST。

- [x] **设计 AST 节点体系**（`include/minicc/ast.h` / `src/ast.cpp`）
  - 区分声明（`Program`、`FunctionDecl`、`VarDecl`、`ParamDecl`）、语句（`BlockStmt`、`IfStmt`、`WhileStmt`、`ReturnStmt`、`ExprStmt`）和表达式（`LiteralExpr`、`VarExpr`、`UnaryExpr`、`BinaryExpr`、`AssignExpr`、`CallExpr`）。
  - 提供统一 `--ast` / `--dump-ast` 打印接口。
- [x] **升级表达式与语句解析**（递归下降 + 运算符优先级 / Pratt 解析）
  - 表达式优先级与结合性：`=`（右结合）< `||` < `&&` < `== !=` < `< <= > >=` < `+ -` < `* /` < 一元 `- !` < 调用 `foo(...)` / 括号 / 字面量（含 `FLOAT`）。
  - 控制流语句：`if (...) ... [else ...]`、`while (...) ...`、嵌套块 `{ ... }`。
  - 函数与声明：形参列表、实参调用、无初始化声明（`int a;`）、逗号多变量声明（`int a = 1, b = 2;`）、允许声明与语句混排与顶层全局变量声明。
- [x] **补充 CTest 用例**：覆盖优先级、结合性、悬空 `else`、嵌套控制流、语法错误恢复/定位。

### Phase 2：语义分析（Semantic Analysis，已完成）
实现 `include/minicc/sema.h` / `src/sema.cpp`，并在 `DiagnosticKind` 中增加 `Semantic`。

- [x] **源码位置增强**：在 `Token`、`AST` 与 `Diagnostic` 中补充 1-based 列号 `column`，统一 `format_diagnostic` 输出 `at line L, col C`。
- [x] **作用域与符号表（`SymbolTable`）**：支持全局作用域、函数作用域（形参与函数体顶层共享）、块级嵌套作用域的进入与退出及遮蔽。
- [x] **类型与静态检查**：
  - 变量/函数未声明使用、同一作用域内重复定义、符号类别误用（函数当变量/变量当函数）。
  - 两遍分析预注册函数签名（支持直接递归、相互递归与前向调用，重复定义保留首次签名）。
  - 赋值左值合法性检查（禁止 `1 = a`、`(a + b) = 1`、`foo = 1`）。
  - 函数调用参数个数与类型匹配检查。
  - 表达式类型推导与隐式转换规则（`int` → `float` 宽化、禁止 `float` → `int` 窄化、标准 C 数值条件/逻辑语义）、`return` 类型校验与 `Error` 类型防级联误报。
- [x] **补充语义测试与 CLI 接入**：新增 `minicc_sema` CTest 用例组，CLI 默认接入语义检查并新增 `--check` 选项。

### Phase 3：树遍历解释器与工程收尾（已完成）
实现 `include/minicc/interpreter.h` / `src/interpreter.cpp`，并在 `DiagnosticKind` 中增加 `Runtime`。

- [x] **运行时值与环境帧**：
  - 定义强类型运行时值 `Value`（封装 `std::variant<std::int64_t, double>`）与 `format_value()`。
  - 实现全局作用域 + 独立调用栈帧 + 块级环境链及 RAII 守卫（支持局部变量遮蔽、词法作用域隔离与函数递归/相互递归）。
- [x] **执行引擎**：
  - 支持算术/关系/逻辑运算（含 `&&`、`||` 短路求值）、`int → float` 隐式宽化、整/浮点除零与 64 位有符号整数溢出检测。
  - 基于显式 `ControlFlow` 实现 `if/else`、`while`、函数调用与 `return` 控制流传递（普通函数未 `return` 报运行时错误，`return` 类型校验精确指向 `return` 语句行列号，`main()` 按 C99 惯例默认返回 `0`），并内置调用栈深度与步数保护。
- [x] **内置函数、CLI 与工程打磨**：
  - 在 `SemanticAnalyzer` 与 `Interpreter` 协同提供内置 `print(x)`（支持 `int`/`float`，通过 `InterpreterOptions::output` 注入 `std::ostream*`，不直接写死 `std::cout`）。
  - 扩展 CLI 参数：`--tokens`、`--ast`/`--dump-ast`、`--check`、`--run` 与 `--print-result`，统一所有诊断输出至 `stderr`。
  - 项目正式更名为 `minicc`（v0.1.0），移除遗留 `syntax_tree` 模块，抽取公共工具头 `include/minicc/detail/utils.h`，补齐 `README.md` 与 `examples/` 示例。

### Phase 4（v0.2.0）：实用运算符、控制流、基础类型与只读字符串/多参 `print`（已完成）
- [x] `TokenType` 细化：将 `RelOp` 拆分为 `Equal`/`NotEqual`/`Less`/`LessEqual`/`Greater`/`GreaterEqual`。
- [x] 运算符增强：`%` 取模（仅整型，含除零与 `INT64_MIN % -1` 溢出检查）、复合赋值（`+=` `-=` `*=` `/=` `%=`）、前/后缀 `++`/`--`（仅 `int`/`float` 左值，含 64 位溢出检查）。
- [x] 控制流扩展：`for (init; cond; step) stmt`（独立词法作用域、`continue` 先执行 `step`）、`break;` 与 `continue;`（语义循环深度检查 + 运行时 `ControlFlow` 捕获）。
- [x] 基础类型与输出：`void`（仅作返回类型、支持 `return;` 与末尾自动返回）、`bool`（`true`/`false`、`bool → int → float` 宽化与目标 `bool` 真值转换）、只读字符串字面量 `"..."`（含常见转义与词法错误检查）与多参数内置 `print(...)`。
- [x] 补齐 5 组 CTest 单元测试与综合示例 `examples/primes.c`，定版为 **v0.2.0**。

### Phase 5（v0.3.0）：字节码编译器与栈式虚拟机（已完成）
在现有前端（`Lexer → Parser → Sema`）之后新增字节码后端，形成**树遍历解释器 + 字节码虚拟机**双执行引擎架构：

- [x] **字节码指令集与反汇编器**（`include/minicc/bytecode.h` / `src/bytecode.cpp`）
  - 设计紧凑指令集（常量池加载、全局/局部槽位读写、算术/取模/比较/逻辑/类型转换、无条件与条件跳转、函数调用、多参 `print` 与返回），携带指令源码行/列信息与 `disassemble()` 格式化输出。
- [x] **AST → 字节码编译器**（`include/minicc/compiler.h` / `src/compiler.cpp`）
  - 编译期完成局部变量栈槽位（`slot`）分配与作用域生命周期管理，消除运行时哈希表变量查找。
  - 实现短路逻辑（`&&`/`||`）、`if`/`else`、`while`/`for`（含 `break`/`continue` 跳转回填）与全局初始化入口编译。
- [x] **栈式虚拟机（Stack VM）**（`include/minicc/vm.h` / `src/vm.cpp`）
  - 复用 `Value`、`InterpreterOptions`（输出流注入、调用栈深度、最大指令步数）、`RunResult` 与 `detail/runtime_ops.h`。
  - 完整对齐解释器运行时语义（除零、64 位整数溢出、`main()` 隐式返回 `0`、普通非 `void` 函数缺少 `return` 检测等）。
- [x] **CLI 与差分测试**：
  - CLI 新增 `--disasm`（打印字节码反汇编）与 `--vm`（用字节码虚拟机执行，兼容 `--print-result`）。
  - 新增第 6 组 CTest `minicc_vm`，对覆盖全部特性的测试程序执行 **Interpreter vs VM 差分对拍测试**（输出、返回值、错误类型一致）。

### 后续可选方向（按需探索）
- [ ] 字符字面量 `'a'`、一维/多维数组（`[]`）与结构体（`struct` + `.` 成员访问）。
- [ ] 三地址码 IR（TAC）与基础优化（常量折叠、死代码消除）。
- [ ] Clang 风格源码行高亮报错与交互式 REPL。

---

## 三、开发约束备忘

1. **纯标准 C++20**：不引入平台专属头文件，保持 macOS 与 Windows 原生可编译。
2. **库与 CLI 解耦**：核心模块（`minicc_core`）禁止使用全局变量、禁止直接 `exit()` 或写死 `std::cout`，统一通过返回值与 `Diagnostic` 传递结果。
3. **代码质量红线**：每次改动后确保全量编译 **0 警告 0 错误**、`ctest --output-on-failure` 全部通过，且全项目 `.h`/`.cpp` 通过 `.clangd` 检查 **0 告警**。
