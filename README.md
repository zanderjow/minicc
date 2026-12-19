# minicc

`minicc` 是一个使用纯标准 **C++20** 编写的小型 C 语言编译器前端、树遍历解释器与字节码虚拟机（v0.3.0），实现了完整的 `Lexer → Parser (AST) → Semantic Analyzer → Interpreter / (BytecodeCompiler → Stack VM)` 双执行引擎流水线。

## 核心特性

- **零外部依赖、纯标准 C++20**：不引入平台专属头文件，支持 macOS 与 Windows 原生构建。
- **库与 CLI 解耦**：核心模块封装为静态库 `minicc_core`，无全局变量、不直接调用 `exit()`、不写死 `std::cout`，统一通过返回值、注入输出流与 `Diagnostic` 结构传递结果。
- **完整前端与解释执行**：
  - **词法分析（Lexer）**：支持关键字（`struct`、`if`、`else`、`while`、`for`、`break`、`continue`、`return`、`true`、`false`）、基础类型（`int`、`float`、`bool`、`void`）、标识符、十/八/十六进制整数、浮点数（含科学计数法）、只读字符串字面量（含 `\n`/`\t`/`\r`/`\\`/`\"`/`\0` 转义）、算术/取模/自增自减/复合赋值/独立关系/逻辑运算符、界符、`//` 与 `/* */` 注释，并精确追踪 1-based 行/列号。
  - **语法分析与强类型 AST（Parser）**：采用递归下降 + Pratt 表达式解析，支持完整运算符优先级与结合性（含后缀/前缀 `++`/`--` 与右结合复合赋值）、`if`/`else`、`while`、`for`、`break`、`continue`、悬空 `else`、嵌套块、多变量声明、块内声明与语句混排及语法错误恢复。
  - **语义分析（Sema）**：支持全局/函数/块级及 `for` 语句独立词法作用域与遮蔽、两遍函数签名预注册（直接递归、相互递归、前向调用）、`bool → int → float` 隐式宽化与目标 `bool` 真值转换、禁止 `float → int` 隐式窄化、`void` 返回与表达式约束、循环深度校验（禁止循环外 `break`/`continue`）、左值与 `%`/`++`/`--`/复合赋值校验，以及多参数内置 `print(...)`。
  - **树遍历解释器（Interpreter）**：强类型运行时值 `Value`（`void`/`int`/`float`/`bool`/`string`）、独立调用栈帧与 RAII 作用域守卫、短路逻辑求值、`for` 循环（`continue` 正确执行 `step`）、整/浮点除零与 64 位整数溢出检测（含 `%` 与 `++`/`--`）、`main()` C99 隐式返回 `0`，以及调用深度与执行步数保护。
  - **字节码编译器与栈式虚拟机（Compiler / VM）**：34 条紧凑字节码指令、`disassemble()` 反汇编、编译期局部槽位分配与块级复用、全局 `<init>` 初始化入口、短路逻辑与循环跳转回填，与 `Interpreter` 共享底层算术/溢出/转换逻辑并通过 `minicc_vm` 差分对拍测试。

## 流水线架构

```text
Source Code
    │
    ▼
  Lexer          (include/minicc/lexer.h, src/lexer.cpp)
    │  std::vector<Token>
    ▼
  Parser         (include/minicc/parser.h, src/parser.cpp)
    │  Program AST (include/minicc/ast.h)
    ▼
  Sema           (include/minicc/sema.h, src/sema.cpp)
    │  Type & Scope Checked AST
    ├──► Interpreter      (include/minicc/interpreter.h, src/interpreter.cpp)
    │         Execution Result & Output Stream
    └──► BytecodeCompiler (include/minicc/compiler.h, src/compiler.cpp)
              │  BytecodeModule (include/minicc/bytecode.h, src/bytecode.cpp)
              ├──► disassemble()  (--disasm)
              └──► VirtualMachine (include/minicc/vm.h, src/vm.cpp)
                        Execution Result & Output Stream
```

## 目录结构

```text
minicc/
├── CMakeLists.txt                     # CMake 构建配置：minicc_core + minicc CLI + CTest
├── CMakePresets.json                  # 跨平台 CMake 预设（Ninja + Debug + compile_commands.json）
├── .clangd                            # 静态分析规则（UnusedIncludes: Strict, clang-tidy）
├── README.md                          # 项目说明文档
├── ROADMAP.md                         # 架构总览与演进路线图
├── examples/
│   ├── fibonacci.c                    # 递归斐波那契示例
│   ├── mixed_math.c                   # 混合 int/float 计算与控制流示例
│   └── primes.c                       # Phase 4.1 综合示例（for/break/continue/%/++/bool/void/多参 print）
├── include/minicc/
│   ├── detail/
│   │   ├── runtime_ops.h              # 共享运行时算术、溢出、转换与诊断工具
│   │   └── utils.h                    # 内部共享工具（Overloaded、TransparentStringHash）
│   ├── ast.h                          # 强类型 AST 节点与 format_ast()
│   ├── bytecode.h                     # 字节码指令集、模块结构与反汇编接口
│   ├── compiler.h                     # AST → 字节码编译器接口
│   ├── diagnostic.h                   # 统一诊断结构与格式化接口
│   ├── token.h                        # TokenType 与 Token
│   ├── lexer.h                        # 词法分析器接口
│   ├── parser.h                       # 语法分析器接口
│   ├── sema.h                         # 符号表与语义分析器接口
│   ├── interpreter.h                  # 运行时值与树遍历解释器接口
│   └── vm.h                           # 栈式字节码虚拟机接口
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
│   └── main.cpp                       # CLI 入口
└── tests/
    └── minicc_tests.cpp               # 单元测试（分 6 组接入 CTest）
```

## 构建与测试

使用任意支持 C++20 的编译器（Clang / GCC / MSVC）、CMake 3.28+ 与 Ninja，通过 `CMakePresets.json` 构建：

```bash
cmake --preset default
cmake --build build/default
ctest --test-dir build/default --output-on-failure
```

> Windows 命令行请在 Developer PowerShell for VS 中执行（或直接通过 VS Code CMake Tools 构建）；macOS 需先安装 `ninja`（如 `brew install ninja`）。

## CLI 用法

```text
Usage: minicc [--tokens | --ast | --dump-ast | --check | --run | --disasm | --vm] [--print-result] [source_file | -]
  --tokens        Run lexer and print tokens.
  --ast           Alias for --dump-ast.
  --dump-ast      Run lex/parse/sema and print the AST (default).
  --check         Run lex/parse/sema checks without printing AST.
  --run           Run lex/parse/sema and execute main().
  --disasm        Compile to bytecode and print disassembly.
  --vm            Compile to bytecode and execute on stack VM.
  --print-result  Print main() return value to stdout (requires --run or --vm).
  Reads source code from stdin when no file or '-' is given.
```

> 所有词法、语法、语义与运行时诊断均统一输出到 `stderr`；成功执行返回退出码 `0`，出现错误返回 `1`。

### 运行示例

```bash
# 查看词法 Token 流
./build/default/minicc --tokens examples/fibonacci.c

# 打印语义校验后的 AST
./build/default/minicc --ast examples/fibonacci.c

# 仅执行前端静态检查
./build/default/minicc --check examples/mixed_math.c

# 解释执行示例程序
./build/default/minicc --run examples/fibonacci.c
./build/default/minicc --run examples/primes.c

# 解释执行并额外打印 main() 返回值
./build/default/minicc --run --print-result examples/fibonacci.c

# 打印字节码反汇编
./build/default/minicc --disasm examples/primes.c

# 使用栈式虚拟机执行并打印返回值
./build/default/minicc --vm --print-result examples/fibonacci.c
./build/default/minicc --vm examples/primes.c

# 从标准输入执行
printf 'int main() { print(40 + 2); return 0; }\n' | ./build/default/minicc --run
```
