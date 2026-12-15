# minicc 项目总览与演进路线图

本文档用于记录 `minicc` 在完成现代 C++20 架构重构与 Phase 3 工程收尾（v0.1.0）后的现状总览，以及后续演进规划清单。

---

## 一、当前目录结构（v0.1.0）

```text
minicc/
├── CMakeLists.txt                     # CMake 构建配置：minicc_core 静态库 + minicc CLI + CTest
├── .clangd                            # 静态分析规则（-Wall -Wextra, UnusedIncludes: Strict, clang-tidy）
├── README.md                          # 项目说明、构建命令与 CLI 示例
├── ROADMAP.md                         # 本文档
├── examples/
│   ├── fibonacci.c                    # 递归斐波那契示例
│   └── mixed_math.c                   # 混合 int/float 计算与控制流示例
├── include/minicc/
│   ├── detail/
│   │   └── utils.h                    # 内部共享工具（Overloaded、TransparentStringHash）
│   ├── ast.h                          # 强类型 AST 节点（声明/语句/表达式，含行/列号）与 format_ast()
│   ├── diagnostic.h                   # DiagnosticKind(Lexical/Syntactical/Semantic/Runtime)、Diagnostic 与格式化接口
│   ├── token.h                        # TokenType (enum class)、Token（含行列号与解析后 int_value）
│   ├── lexer.h                        # LexResult、Lexer（std::string_view 无状态扫描，追踪行/列号）
│   ├── parser.h                       # ParseResult、Parser（递归下降 + Pratt 解析并产出 AST）
│   ├── sema.h                         # TypeKind、SymbolTable、SemaResult、SemanticAnalyzer（语义分析）
│   └── interpreter.h                  # Value、InterpreterOptions、RunResult、Interpreter（树遍历解释器）
├── src/
│   ├── ast.cpp
│   ├── diagnostic.cpp
│   ├── token.cpp
│   ├── lexer.cpp
│   ├── parser.cpp
│   ├── sema.cpp
│   ├── interpreter.cpp
│   └── main.cpp                       # CLI 入口（支持 --tokens / --ast / --dump-ast / --check / --run / --print-result）
└── tests/
    └── minicc_tests.cpp               # 单元测试（分 lexer / parser / sema / interpreter / errors 五组接入 CTest）
```

### 当前能力边界
- **词法层（覆盖经典 C-- 约 80%+）**：已支持关键字（`struct`、`if`、`else`、`while`、`return`）、类型（`int`、`float`）、标识符、十/八/十六进制整数、浮点数（含科学计数法）、算术/逻辑/关系/赋值运算符、界符与 `//`、`/* */` 注释。
- **语法与 AST 层（Phase 1 完成）**：已升级为递归下降 + Pratt 解析器，产出强类型 AST（`Program`、`FunctionDecl`、`VarDecl`、`ParamDecl`、`BlockStmt`、`IfStmt`、`WhileStmt`、`ReturnStmt`、`ExprStmt`、`LiteralExpr`、`VarExpr`、`UnaryExpr`、`BinaryExpr`、`AssignExpr`、`CallExpr`），支持完整运算符优先级与结合性、悬空 `else`、嵌套块、形参/实参、逗号多变量声明、块内声明语句混排及语法错误恢复；已移除历史 CST 兼容模块（`syntax_tree`）。
- **语义分析层（Phase 2 完成）**：已补充全链路 1-based 列号追踪与 `at line L, col C` 统一诊断格式；实现 `SymbolTable`（全局/函数/块级三层作用域，形参与函数体顶层共享作用域、内层块支持遮蔽）与两遍 `SemanticAnalyzer`（函数签名预注册支持直接递归、相互递归与前向调用，重复函数保留首次签名不覆盖，预注册内置函数 `print`）；支持 `int`/`float` 算术提升与 `int → float` 隐式宽化、禁止 `float → int` 隐式窄化、标准 C 数值条件/逻辑语义、左值检查、调用参数/返回类型校验与 `Error` 占位类型错误恢复；CLI 默认接入完整前端流水线并支持 `--check` 模式。
- **解释执行层与工程收尾（Phase 3 完成）**：已实现树遍历解释器 `Interpreter`（`Value` 强类型值封装、全局与独立调用栈帧词法作用域、RAII 作用域守卫、基于显式 `ControlFlow` 的无异常控制流传递），支持算术/关系/短路逻辑运算、整数溢出与整/浮点除零检测、函数递归与相互递归、`return` 语句精确行列号错误定位、内置 `print(x)`（通过 `std::ostream*` 注入，与 `std::cout` 解耦）、`main()` C99 隐式返回 `0` 及调用深度/执行步数保护；CLI 统一将所有阶段诊断输出至 `stderr`，并支持 `--tokens`、`--ast`、`--check`、`--run` 与 `--print-result`。

### 常用构建与验证命令
```bash
# 配置与编译
cmake -S . -B out/build/debug -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build/debug

# 运行单元测试
ctest --test-dir out/build/debug --output-on-failure

# 运行主程序（stdin 或文件；支持 --tokens / --ast / --dump-ast / --check / --run / --print-result）
./out/build/debug/minicc --tokens examples/fibonacci.c
./out/build/debug/minicc --ast examples/fibonacci.c
./out/build/debug/minicc --check examples/mixed_math.c
./out/build/debug/minicc --run examples/fibonacci.c
./out/build/debug/minicc --run --print-result examples/fibonacci.c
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

### Phase 4：语言特性与架构进阶（按需扩展）
在最小闭环（词法 → AST → 语义 → 解释器）跑通后，可按兴趣继续扩展：

- [ ] **词法与语法增强**：
  - 常用补充：`%` 取模、`for` / `break` / `continue`、`void`、`bool`（`true`/`false`）、`++`/`--`、复合赋值（`+=` 等）、字符 `'a'` 与字符串 `"..."` 字面量。
  - `TokenType` 细化：将 `RelOp` 拆分为 `Equal`/`NotEqual`/`Less`/`LessEqual`/`Greater`/`GreaterEqual`。
- [ ] **复合数据类型**：一维/多维数组（`[]`）与结构体（`struct` + `.` 成员访问）。
- [ ] **进阶后端方向**：三地址码 IR（TAC）、基础优化（常量折叠、死代码消除）或简易字节码虚拟机（Bytecode VM）。

---

## 三、开发约束备忘

1. **纯标准 C++20**：不引入平台专属头文件，保持 macOS 与 Windows 原生可编译。
2. **库与 CLI 解耦**：核心模块（`minicc_core`）禁止使用全局变量、禁止直接 `exit()` 或写死 `std::cout`，统一通过返回值与 `Diagnostic` 传递结果。
3. **代码质量红线**：每次改动后确保全量编译 **0 警告 0 错误**、`ctest --output-on-failure` 全部通过，且全项目 `.h`/`.cpp` 通过 `.clangd` 检查 **0 告警**。
