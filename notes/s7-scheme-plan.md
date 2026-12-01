# QEmacs 接入 s7 Scheme 扩展语言落地方案与并发开发计划

- **目标版本基线**：`my-qemacs` (`QE_VERSION = "6.5.2"`)
- **文档日期**：2026-12-01
- **核心路线**：以 vendored `s7`（BSD-0，零补丁）作为扩展脚本引擎，默认交付独立动态插件 `plugins/s7/s7bridge.so`；支持通过多 Git Worktree 并发完成从 L0 运行时、L1/L2 双向桥、核心 Hook 到 `*scheme*` REPL 与 Scheme 标准库的完整落地。

---

## 1. 文档元信息与目标范围

### 1.1 目标
为 `my-qemacs` 提供一等 Scheme 扩展语言能力，同时保持 QEmacs 极简核心与 `qescript` 既有生态兼容：
1. **默认形态（插件优先）**：编译为独立动态插件 `plugins/s7/s7bridge.so`（安装至 `~/.qe/s7bridge.so`），`qe` 启动时自动 `dlopen`，主二进制体积零增长。
2. **可选静态编入（Stage 4）**：参照 [TREESITTER.md](../TREESITTER.md) 的工程风格，在 `./configure` / `Makefile` 中提供 `--enable-s7`（默认关闭，`tqe` 强制关闭）。
3. **双向扩展能力**：
   - Scheme 调用 QEmacs：泛型命令桥 `(qe-cmd ...)` 覆盖 507+ 内置命令 + ~51 个精选有返回值/校验/异步/Hook C 原语 + L3 纯 Scheme 标准库 `qe-core.scm`。
   - QEmacs 调用 Scheme：`(qe-define-command ...)` 将 Scheme 过程注册为原生 `CmdDef`，直接进入 `M-x` 补全、支持 minibuffer 参数提示、可被键位绑定并支持热重载。

### 1.2 明确范围边界

| 分类 | 范围界定 | 说明 |
|---|---|---|
| **支持目标** | `qe`（TTY 交互模式 + 无 TTY headless/batch 模式） | 重点打磨终端 TTY 下的 `C-g` 中断、无 stderr 污染、批处理 `+load`/`--s7-load` |
| **明确不做：X11 / `xqe`** | **完全排除** | 不处理 `xqe` / `x11.c` 事件检测、图形窗口刷新或相关构建目标 |
| **明确不做：`tqe`** | **永远排除** | `CONFIG_TINY` 下完全不编入、不加载任何 s7 相关代码 |
| **明确不做：改 `s7.c`** | **零补丁 vendor** | 通过 `s7_call_with_catch` + 端口重定向实现完整报错，不维护 `s7.c` 本地 patch |
| **明确不做：替换 `qescript`** | **共存不破坏** | `~/.qe/config`、`-q`、`+load`、`+eval` 原有 `qescript` 语义完全保留 |
| **明确不做：全量 R7RS / 沙箱** | **轻量实用主义** | 只用 s7 内建 + `qe-core.scm`；`.qerc.scm` 仅做白名单防误操作环境，不宣称构成对抗级安全沙箱 |

---

## 2. 前期调研核验与关键技术修正（8 条硬约束）

以下 8 条约束均已对照仓库源码与 s7 源码逐行核验，所有参与开发的 Agent 必须严格遵守：

### 约束 1：零补丁错误处理（`s7_call_with_catch` + 端口重定向）
- 前期原型中 `(catch 'tag (car 5) ...)` 未能捕获错误，原因是 [s7.h](/tmp/s7.h#L149-L151) 要求：
  1. `tag` 传 `#t`（`s7_t(sc)`）才能匹配所有错误类型；
  2. 第 2 参数必须是 0 参 `thunk`（即 `(lambda () ...)`）。
- 正确实现：
  - 所有 C→Scheme 求值统一经过 `s7_call_with_catch(sc, s7_t(sc), thunk, c_err_handler)`；
  - 用 `s7_open_output_function` 接管 `s7_set_current_output_port` 与 `s7_set_current_error_port`（`s7.h:398-418`），分别写入 `DynBuf out_buf` / `err_buf`（或直出到活跃的 `*scheme*` REPL buffer），彻底封死 s7 向终端 `stdout`/`stderr` 输出从而破坏 TTY 界面的路径；
  - 在 `c_err_handler` 中从 `(owlet)` 读取 `error-file`、`error-line`，用 `s7_format` 格式化错误消息，再调 `s7_stacktrace(sc)` 获取调用栈。
- 收益：**无需修改 `plugins/s7/vendor/s7.c` 一行代码**，随时可无痛升级上游 s7。

### 约束 2：TTY 与 Headless 模式下的 `C-g` 中断与超时控制
- `tty.c:481` 设置了 `tty.c_lflag &= ~(ECHO | ECHONL | ICANON | IEXTEN | ISIG);`，TTY 原始模式下按 `C-g`（甚至 `C-c`）**不会发送 `SIGINT`**。
- 必须采用**双路径中断检查**（供 `s7_set_begin_hook` 与各 `qe-*` 原语入口调用）：
  1. **快路径标记**：检查 QEmacs 已导出的 `qe__fast_test_event_poll_flag`（由 `qe.c:11020-11053` 的 20ms `SIGVTALRM` 周期置 `1`），常规执行几乎零开销。
  2. **TTY 检测**：经过 150ms 宽限期（避免短求值被正常打字 typeahead 误中断）后，若 `qe__is_user_input_pending()`（`tty.c:740-753` 非阻塞 `select`）返回真，则在非阻塞下从 `fileno(qs->screen->STDIN)` 读取 1 字节：
     - 若为 `0x07`（`C-g`）：置 `st->interrupted = 1`，触发 `s7_quit(sc)` / hook 置 `*val = true`；
     - 若非 `0x07`：通过 `qe_unget_key(qs, ch)` 归还输入队列（只读单字节 ASCII，或按 `qs->screen->dpy.name` 为 `"tty"` 时才执行）。
  3. **Headless / CI 回退 + 超时保护**：求值期间安装临时 `SIGINT` 处理器置 `volatile sig_atomic_t` 标志（求值结束立即恢复原 handler），同时支持变量 `s7-eval-timeout-ms`（默认 `0` 不限，测试中可设如 `200` ms 兜底）。
- **已验证边界**：在 `s7.c:97571-97576` 中，`OP_BEGIN_HOOK` 仅在多表达式块（`is_pair(cdr(sc->code))`）触发；单表达式尾递归死循环 `(let loop () (loop))` 或被优化为 `OP_DOX_NO_BODY` 的空体 `do` 循环不会进 `begin_hook`。因此必须在所有 `qe-*` 原语入口也调一次 `qe_s7_check_interrupt(sc)`，并在用户文档中明示该边界。

### 约束 3：非交互替换用 `do_replace_string`，正则用 `lre_compile` / `lre_exec`
- `search.c:1448-1483` 的 `do_query_replace` 传入 `noask = 0`（会抓键盘等待用户确认），**不可**用于非交互脚本。
- 非交互替换必须调用 `search.c:1485-1520` 的 `do_replace_string(s, search_str, replace_str, argval)`（`noask = 1`，已从 `./qe` 导出）。
- 只读正则匹配直接复用 `./qe` 已导出的 `lre_compile` / `lre_exec`（`libregexp.h`），实现无光标副作用、可返回捕获组范围的 `(qe-re-search-forward ...)`。

### 约束 4：多编码 / CRLF 安全的 `qe-buffer-string`
- 当 buffer 不是 UTF-8 或使用 CRLF 时，转码为 UTF-8 后的字节数可能超过 `s->b->total_size`。
- 必须严格参照 `qescript.c:1415-1420`：先调用 `eb_get_region_content_size(b, start, stop)`（`buffer.c:2519-2537`）计算精确字节数，分配 `len + 1` 缓冲区，调用 `eb_get_region_contents(b, start, stop, buf, len + 1, 0)`，再用 `s7_make_string_with_length(sc, buf, actual_len)` 返回二进制安全字符串。

### 约束 5：泛型命令桥 `qe-cmd` 的 5 项规范
1. **标志位剥离与守卫**：`d->spec` 开头可能同时存在 `*`（只读禁止）和 `#`（禁止在 popup/minibuf 运行），需参照 `qe.c:5990-6011` 用循环逐个剥离并检查 `check_read_only(s)` 与 `s->flags & (WF_POPUP | WF_MINIBUF)`，不满足时抛 Scheme 错误而非静默返回。
2. **完整默认值镜像**：对齐 `qescript.c:1179-1201`，处理 `RAW_ARGVAL -> NO_ARG`、`NUM_ARGVAL -> 1`、`NEG_ARGVAL -> -1`、`USE_MARK -> s->b->mark`、`USE_POINT -> s->offset`、`USE_ZERO -> 0`、`USE_BSIZE -> s->b->total_size`、`USE_KEY -> qs->last_key`。
3. **显式 `'q'` 取反**：当类型为 `CMD_ARG_INT | CMD_ARG_NEG_ARGVAL` 且调用方显式传参时，必须乘 `-1`（`qescript.c:1226-1227`，如 `backward-char` / `previous-line`）。
4. **参数数量与字符串生命周期**：必填 `'n'`/`'s'` 缺失或多余实参时抛 `s7_wrong_number_of_args_error`（严禁填 `0`/`NULL`）；字符串实参通过 `qe_strdup` 拷贝后传入 `call_func`，调用后统一 `qe_free`（防止命令回调引发 s7 GC 移动字符串指针）。
5. **调用上下文维护**：`call_func` 前后维护 `qs->this_cmd_func`、`qs->last_cmd_func`、`qs->ec.function`（`qescript.c:1248-1252`），并在返回后用 `qe_check_window(qs, &s)` 校验窗口存活。

### 约束 6：状态栏前缀吞噬防护与错误缓冲命名
- 错误与消息日志缓冲名均为**小写**：`*errors*`（`qe.c:7628, 12936`）与 `*messages*`（`qe.c:7629`）。
- `put_status`（`qe.c:7569-7590`）会剥离消息字符串开头所有 `\007`、`\006`、`|`、`~`、`!`、`&` 标志；若 Scheme 错误文本恰好以 `~` 开头，错误会被当作静默状态吞掉。
- 规则：桥层调用 `put_error` / `put_status` 时**必须加 `"s7: "` 固定前缀**，且调用前保存并设置 `qs->ec = { .function = ..., .filename = ..., .lineno = ... }`，调用后恢复，从而自动生成标准的 `file:line: s7: ...` 记录到 `*errors*`。

### 约束 7：反向注册原生命令（`qe-define-command`）与生命周期约束
- `qe_register_commands(qs, mode, def, -1)`（`qe.c:456-497` 与 `qe.c:252-260, 6879-6921`）原生支持动态分配的 `CmdDef`。
- 通过在拼接后的 `CmdDef.spec` 末尾追加伪参数 `'v'`，令 `CmdDef.val`（24-bit `signed int`）携带 `cmd_id`，即可仅用 6 个静态 C trampoline（`ESi` / `ESii` / `ESsi` / `ESiii` / `ESsii` / `ESssi`）将任意 0~2 个交互参数的 Scheme 过程注册为原生 QEmacs 命令。
- **模块加载与退出时序**：
  - `qe_load_all_modules`（`qe.c:12820`）在 `qe_new_window`（`12829`）和 `qe_parse_command_line`（`12840`）**之前**运行，因此 `__qe_module_init` 绝对禁止访问 `qs->active_window` 或初始化 s7，只负责版本校验、注册命令/变量/CLI 选项/config loader；
  - 动态 `.so` 加载器（`qe.c:12659-12716`）退出时不自动调 `__qe_module_exit`，因此须同时提供 `qe_module_exit(...)`（供静态链接走 `qe_exit_all_modules`）和 `#ifdef QE_MODULE` 下的 `__attribute__((destructor))`，保证 `./qe --free-everything` 干净释放 `s7_free`；
  - `__qe_module_init` 须校验运行时 `str_version` 与编译期 `QE_VERSION`（及结构体关键尺寸校验），防止主程序修改 `qe.h` 后旧 `s7bridge.so` 发生 ABI 错位。

### 约束 8：Hook 挂载点精确位置与命名防冲突
- 模式切换 hook 必须放在 **`edit_set_mode()`** 末尾（`qe.c:3102`），跳过 `WF_MINIBUF | WF_POPUP` 窗口；不可放 `do_set_mode()`（打开文件自动探测模式时不走 `do_set_mode`）。
- 保存 hook 区分 **`QE_HOOK_BEFORE_SAVE`**（`do_save_buffer()` 中 `eb_save_buffer(s->b)` 之前，`qe.c:9994-10005`）与 **`QE_HOOK_AFTER_SAVE`**（`eb_save_buffer` 成功之后，`qe.c:10004` 及 `do_save:` 分支 `qe.c:10070`）。
- **命名防冲突**：C 原语**全部使用 `qe-` 前缀**（如 `qe-point`、`qe-insert`、`qe-bind`、`qe-report-error`、`qe-load-file`），严禁将 C 原语命名为 `error` / `load` / `read` / `write` / `delete` 以免覆盖 R5RS/s7 内建过程；L3 `qe-core.scm` 仅对无冲突接口提供短别名。

---

## 3. 目录布局与跨 Worktree 冻结接口契约

### 3.1 目标文件树

```text
my-qemacs/
├── S7_SCHEME.md                     # 用户与开发文档（对齐 TREESITTER.md 风格）
├── Makefile                         # 新增 s7-plugin / install-s7-plugin / test-s7 目标
├── configure                        # (可选 Stage 4) --enable-s7 静态编入开关
├── qe.h / qe.c                      # Stage 3-4: 通用 QEHookId + QEConfigLoaderFunc (~70 行)
├── lang/lisp.c                      # Stage 3/Wave 1: 补全 scheme_keywords 高亮
├── plugins/
│   ├── Makefile                     # 保留原示例，可补充调用 s7 插件构建说明
│   └── s7/
│       ├── Makefile                 # 独立编译 s7bridge.so（单独缓存 vendor/s7.o）
│       ├── vendor/
│       │   ├── s7.c                 # 上游 BSD-0 原版（严禁修改）
│       │   ├── s7.h
│       │   └── UPSTREAM.txt         # 上游版本/日期/URL/SHA256 记录
│       ├── qe_s7_internal.h         # Wave 0 冻结的跨文件 ABI 契约
│       ├── qe_s7.c                  # L0: 模块入口、懒初始化、端口、报错、中断、eval 命令
│       ├── qe_s7_cmd.c              # L1: qe-cmd、qe-define-command、qe-bind/unbind/key-binding
│       ├── qe_s7_prim.c             # L2: ~34 个核心读写/搜索/正则/变量/UI/异步原语
│       ├── qe_s7_hooks.c            # Stage 3-4: Scheme hook 注册分派 & 原生 .scm 配置加载器
│       ├── qe_s7_repl.c             # Stage 2: *scheme* 交互式 REPL ModeDef
│       └── lib/
│           └── qe-core.scm          # L3: 宏、DSL 与安全短别名标准库
└── tests/
    └── s7/
        ├── run.sh                   # 无 TTY 自动化 E2E 测试（显式测仓库 ./qe）
        ├── test_pty.py              # Python PTY 测试（真实 TTY C-g 与 *scheme* REPL）
        ├── fixtures/                # 多编码、CRLF、只读、多行中文测试夹具
        └── cases/                   # 01_basic ~ 12_stdlib 用例 (.qe/.scm/.expected)
```

### 3.2 Wave 0 冻结契约：`plugins/s7/qe_s7_internal.h`

Wave 0 必须先落盘并冻结以下接口，Wave 1 / Wave 2 所有并发 Worktree **只读依赖**本头文件，严禁在并发分支中私自改动结构体布局或函数签名：

```c
#ifndef QE_S7_INTERNAL_H
#define QE_S7_INTERNAL_H

#include "qe.h"
#include "variables.h"
#include "s7.h"

#define QE_S7_MAX_EVAL_DEPTH   16
#define QE_S7_ABI_MAGIC        0x51455337u /* "QES7" */

typedef struct QES7State {
    uint32_t abi_magic;
    size_t qe_state_size;
    size_t edit_state_size;
    QEmacsState *qs;
    s7_scheme *sc;
    int initialized;
    int eval_depth;
    int interrupted;            /* 0 = none, 1 = C-g / SIGINT, 2 = timeout */
    int eval_start_ms;
    int eval_timeout_ms;        /* registered var: s7-eval-timeout-ms */
    int auto_load_core;         /* registered var: s7-auto-load-core */

    /* GC root table: integer id -> protected s7 object */
    s7_pointer gc_table;
    s7_int gc_table_loc;
    int64_t next_gc_id;

    /* Redirected stdout / stderr ports & capture buffers */
    s7_pointer out_port;
    s7_pointer err_port;
    s7_int out_port_loc;
    s7_int err_port_loc;
    DynBuf out_buf;
    DynBuf err_buf;

    /* Non-NULL while *scheme* REPL is evaluating directly into buffer */
    EditBuffer *repl_buf;
    int last_eval_ok;
} QES7State;

/* ---- L0 Runtime API (implemented in qe_s7.c) ---- */
QES7State *qe_s7_state(void);
int qe_s7_ensure_init(QEmacsState *qs);
EditState *qe_s7_cur_window(s7_scheme *sc);
EditState *qe_s7_require_window(s7_scheme *sc, const char *caller);

/* GC protection registry for callbacks, commands, hooks, timers */
int64_t qe_s7_gc_hold(s7_scheme *sc, s7_pointer obj);
s7_pointer qe_s7_gc_get(s7_scheme *sc, int64_t id);
void qe_s7_gc_release(s7_scheme *sc, int64_t id);

/* Interrupt & timeout check (TTY C-g + headless SIGINT + timeout) */
int qe_s7_check_interrupt(s7_scheme *sc);

/* Unified safe evaluation entrypoints (catch + port capture + error routing) */
int qe_s7_eval_string(EditState *s, const char *code, const char *filename,
                      int lineno, s7_pointer env, s7_pointer *out_val);
int qe_s7_load_file(EditState *s, const char *filename, s7_pointer env);
int qe_s7_call_proc(EditState *s, s7_pointer proc, s7_pointer args,
                    const char *context, s7_pointer *out_val);

/* Error formatting -> status line + *errors* buffer (safe "s7: " prefix) */
void qe_s7_report_error(EditState *s, const char *file, int line,
                        const char *func, const char *msg,
                        const char *stacktrace);

/* ---- Submodule registration & lifecycle hooks ---- */
/* Implemented in qe_s7_cmd.c */
void qe_s7_register_cmd_primitives(QES7State *st);
void qe_s7_cmd_shutdown(QES7State *st);

/* Implemented in qe_s7_prim.c */
void qe_s7_register_editor_primitives(QES7State *st);
void qe_s7_prim_shutdown(QES7State *st);

/* Implemented in qe_s7_hooks.c (stub in Wave 0, real impl in Wave 2) */
void qe_s7_hooks_init(QEmacsState *qs);
void qe_s7_register_hook_primitives(QES7State *st);
void qe_s7_hooks_shutdown(QES7State *st);

/* Implemented in qe_s7_repl.c (stub in Wave 0, real impl in Wave 2) */
void qe_s7_repl_init(QEmacsState *qs);
void qe_s7_repl_shutdown(QES7State *st);

#endif /* QE_S7_INTERNAL_H */
```

> **并行编译机制**：Wave 0 在 `qe_s7_hooks.c` 和 `qe_s7_repl.c` 放入空桩实现（仅提供上述 5 个空函数），同时在 `qe_s7.c` 放入 `qe_s7_register_cmd_primitives` / `qe_s7_register_editor_primitives` 的弱符号或待 Wave 1 各分支自行替换的独立实现。这样 Wave 1 的 4 个 Worktree 无需相互等待即可独立编出完整可运行的 `s7bridge.so`。

### 3.3 Core Hook & Config Loader 冻结头文件契约（`qe.h`）

以下声明由 Wave 1 的 `wt-core-hooks`（Agent D）添加到 `qe.h` 并在 `qe.c` 实现；Wave 2 的 `wt-s7-hooks-config`（Agent F）按此精确签名对接：

```c
/* Hook identifiers for extensible editor events */
typedef enum QEHookId {
    QE_HOOK_BEFORE_SAVE = 0,
    QE_HOOK_AFTER_SAVE,
    QE_HOOK_AFTER_MODE_CHANGE,
    QE_HOOK_AFTER_LOAD_FILE,
    QE_HOOK_NB,
} QEHookId;

typedef void (*QEHookFunc)(EditState *s, void *opaque);

int qe_add_hook(QEmacsState *qs, QEHookId id, QEHookFunc fn, void *opaque);
void qe_remove_hook(QEmacsState *qs, QEHookId id, QEHookFunc fn, void *opaque);
void qe_run_hooks(EditState *s, QEHookId id);

/* Pluggable config / .qerc loader dispatched by extension or basename */
typedef int (*QEConfigLoaderFunc)(EditState *s, const char *filename, int restricted);
int qe_register_config_loader(QEmacsState *qs, const char *ext, QEConfigLoaderFunc fn);
```

---

## 4. 多 Agent / 多 Worktree 并发拆解架构

### 4.1 并发拓扑图（DAG）

```text
                        [master]
                           │
                     Wave 0 (串行, 0.5d)
                  feat/s7-scheme 基线骨架
             vendor s7 + Makefile + internal.h + run.sh
                           │
        ┌──────────────────┼──────────────────┬──────────────────┐
        ▼                  ▼                  ▼                  ▼
  wt-s7-runtime       wt-s7-cmd          wt-s7-prim       wt-core-hooks
   (Agent A)          (Agent B)          (Agent C)          (Agent D)
   L0 运行时          L1 双向命令桥       L2 编辑器原语      qe.h/qe.c Hook
   报错/C-g/eval      qe-cmd/defcmd      buffer/regex/     + ConfigLoader
   + CLI 选项         + 键位 API         var/ui/timer/mb   + scheme_keywords
        │                  │                  │                  │
        └──────────────────┴────────┬─────────┴──────────────────┘
                                    ▼
                         Sync Point 1 (集成合并 1)
                    合入顺序: D -> A -> B -> C
                    验证: ./qe + s7bridge.so + Wave 1 测试全绿
                                    │
               ┌────────────────────┼────────────────────┐
               ▼                    ▼                    ▼
          wt-s7-repl        wt-s7-hooks-config   wt-s7-stdlib-docs
          (Agent E)            (Agent F)            (Agent G)
        *scheme* REPL       Hook 绑定 + 原生       lib/qe-core.scm
        + test_pty.py       init.scm/.qerc.scm     + S7_SCHEME.md
        (含真 TTY C-g)      + 受限白名单环境        + 综合 E2E 用例
               │                    │                    │
               └────────────────────┼────────────────────┘
                                    ▼
                         Sync Point 2 (最终集成与回归)
                    合入顺序: F -> E -> G
                    全量 headless + PTY + --free-everything 验收
                    (可选收尾: configure --enable-s7 静态编入)
```

### 4.2 严格文件所有权矩阵（零合并冲突保证）

| 阶段 | Worktree / 分支 | 独占写入文件（仅允许改这些文件） | 只读参考 | 严禁修改 |
|---|---|---|---|---|
| **Wave 0** | `feat/s7-scheme` | `plugins/s7/vendor/*`, `plugins/s7/Makefile`, `plugins/s7/qe_s7_internal.h`, `plugins/s7/{qe_s7.c,qe_s7_cmd.c,qe_s7_prim.c,qe_s7_hooks.c,qe_s7_repl.c}`(骨架/空桩), `Makefile`, `tests/s7/run.sh`, `tests/s7/fixtures/*` | `qe.h`, `plugins/Makefile` | 其余核心源码 |
| **Wave 1** | `wt-s7-runtime` (A) | `plugins/s7/qe_s7.c`, `tests/s7/cases/01_*` ~ `03_*` | `qe_s7_internal.h`, `qe.h`, `qe.c`, `tty.c` | `qe_s7_cmd.c`, `qe_s7_prim.c`, `qe.h`, `qe.c`, `Makefile` |
| **Wave 1** | `wt-s7-cmd` (B) | `plugins/s7/qe_s7_cmd.c`, `tests/s7/cases/04_*` ~ `06_*` | `qe_s7_internal.h`, `qe.h`, `qe.c`, `qescript.c` | `qe_s7.c`, `qe_s7_prim.c`, `qe.h`, `qe.c` |
| **Wave 1** | `wt-s7-prim` (C) | `plugins/s7/qe_s7_prim.c`, `tests/s7/cases/07_*` ~ `09_*` | `qe_s7_internal.h`, `qe.h`, `buffer.c`, `search.c`, `variables.c` | `qe_s7.c`, `qe_s7_cmd.c`, `qe.h`, `qe.c` |
| **Wave 1** | `wt-core-hooks` (D) | `qe.h`, `qe.c`, `lang/lisp.c` | `variables.h`, `TREESITTER.md` | `plugins/s7/*`, `tests/s7/*`, `x11.c` |
| **Wave 2** | `wt-s7-repl` (E) | `plugins/s7/qe_s7_repl.c`, `tests/s7/test_pty.py` | `qe_s7_internal.h`, `modes/shell.c`, `lang/lisp.c` | `qe_s7_hooks.c`, `qe-core.scm`, `S7_SCHEME.md` |
| **Wave 2** | `wt-s7-hooks-config` (F) | `plugins/s7/qe_s7_hooks.c`, `tests/s7/cases/10_*` ~ `11_*` | `qe.h`, `qe.c`, `qe_s7_internal.h` | `qe_s7_repl.c`, `qe-core.scm`, `S7_SCHEME.md` |
| **Wave 2** | `wt-s7-stdlib-docs` (G) | `plugins/s7/lib/qe-core.scm`, `S7_SCHEME.md`, `plugins/Makefile`, `tests/s7/cases/12_*` | `plugins/s7/qe_s7_*.c`, `TREESITTER.md` | `plugins/s7/qe_s7_*.c`, `qe.h`, `qe.c` |

> **关键设计**：
> 1. Wave 1 中 4 个 Worktree 修改的文件集合交集为 **$\emptyset$**；Wave 2 中 3 个 Worktree 修改的文件集合交集也为 **$\emptyset$**。
> 2. 测试用例目录 `tests/s7/cases/` 按**数字前缀分片**（`01~03` 归 A，`04~06` 归 B，`07~09` 归 C，`10~11` 归 F，`12` 归 G），`run.sh` 动态扫描 `cases/*.qe` / `cases/*.scm` 执行，因此连测试注册表都不会冲突。

### 4.3 Git Worktree 编排操作手册

以下脚本模板可直接用于创建与回收并发 Worktree（建议将 worktree 建在仓库同级目录 `../my-qemacs-wt/` 下，避免污染主仓库扫描）：

```bash
# 0. 确保在 feat/s7-scheme 基线分支（完成 Wave 0 并提交后）
git checkout -b feat/s7-scheme
mkdir -p ../my-qemacs-wt

# 1. 创建 Wave 1 四个并发 Worktree
git worktree add -b s7/wt-runtime    ../my-qemacs-wt/runtime    feat/s7-scheme
git worktree add -b s7/wt-cmd        ../my-qemacs-wt/cmd        feat/s7-scheme
git worktree add -b s7/wt-prim       ../my-qemacs-wt/prim       feat/s7-scheme
git worktree add -b s7/wt-core-hooks ../my-qemacs-wt/core-hooks feat/s7-scheme

# 2. Sync Point 1：按 D -> A -> B -> C 顺序合入 feat/s7-scheme 并验证
git checkout feat/s7-scheme
git merge --no-ff s7/wt-core-hooks
git merge --no-ff s7/wt-runtime
git merge --no-ff s7/wt-cmd
git merge --no-ff s7/wt-prim
make qe && make s7-plugin && make test-s7

# 3. 清理 Wave 1 worktree，创建 Wave 2 三个并发 Worktree
git worktree remove ../my-qemacs-wt/runtime
git worktree remove ../my-qemacs-wt/cmd
git worktree remove ../my-qemacs-wt/prim
git worktree remove ../my-qemacs-wt/core-hooks

git worktree add -b s7/wt-repl         ../my-qemacs-wt/repl         feat/s7-scheme
git worktree add -b s7/wt-hooks-config ../my-qemacs-wt/hooks-config feat/s7-scheme
git worktree add -b s7/wt-stdlib-docs  ../my-qemacs-wt/stdlib-docs  feat/s7-scheme

# 4. Sync Point 2：按 F -> E -> G 顺序合入并做最终全量回归
git checkout feat/s7-scheme
git merge --no-ff s7/wt-hooks-config
git merge --no-ff s7/wt-repl
git merge --no-ff s7/wt-stdlib-docs
make qe && make s7-plugin && make test-s7 && python3 tests/s7/test_pty.py
```

> **提示**：每个独立 worktree 下因为 `qe_s7.c` 属于 Wave 0 基线，Agent B（`wt-s7-cmd`）和 Agent C（`wt-s7-prim`）只需运行 `make qe && make s7-plugin && bash tests/s7/run.sh cases/04_*.qe` 即可直接调用自己新增的原语跑通 E2E 用例，完全不需要等 Agent A 合并。注意若各 Agent 共用同一台机器测试，`tests/s7/run.sh` 必须把 `HOME` 隔离到各自 `mktemp -d` 目录下，绝不写入 `~/.qe`。

---

## 5. 逐 Worktree 详细任务说明书（可直接用作 Agent Brief）

### Wave 0：`feat/s7-scheme`（基线骨架与契约冻结）
- **目标**：搭好可编译、可测试的最小基线，冻结 `qe_s7_internal.h`。
- **独占文件**：
  - `plugins/s7/vendor/s7.c`, `plugins/s7/vendor/s7.h`, `plugins/s7/vendor/UPSTREAM.txt`
  - `plugins/s7/Makefile`
  - `plugins/s7/qe_s7_internal.h`
  - `plugins/s7/qe_s7.c`（最小骨架：能 `s7_init`、`s7-load`、`s7-eval` 并调用 `qe_s7_register_*`、`qe_s7_hooks_init`、`qe_s7_repl_init`）
  - `plugins/s7/qe_s7_cmd.c`、`plugins/s7/qe_s7_prim.c`、`plugins/s7/qe_s7_hooks.c`、`plugins/s7/qe_s7_repl.c`（空桩，实现 `qe_s7_internal.h` 声明的注册/销毁入口）
  - `plugins/s7/lib/qe-core.scm`（初始空文件或最小版本常量）
  - 根 `Makefile`（新增 `s7-plugin`, `install-s7-plugin`, `test-s7` 三个 phony 目标）
  - `tests/s7/run.sh` + `tests/s7/fixtures/*`
- **技术要求**：
  1. `vendor/s7.c`、`vendor/s7.h` 保持与上游一致，在 `UPSTREAM.txt` 记录获取 URL、日期和 `sha256sum`。
  2. `plugins/s7/Makefile` 分离 `vendor/s7.o` 编译，确保改胶水 C 文件增量编译 < 2 秒。
  3. `tests/s7/run.sh` 接受可选用例过滤参数（如 `tests/s7/run.sh 04`），默认扫描 `tests/s7/cases/*.qe`；使用 `mktemp -d` 创建隔离 `HOME`，拷贝 `plugins/s7/s7bridge.so` 与 `plugins/s7/lib/qe-core.scm` 到 `$tmp/home/.qe/`，显式执行仓库 `./qe -nw -q ... </dev/null`，校验 exit code、输出 `diff -u`、以及 **stderr 字节数为 0**（带 `--allow-stderr` 特殊标记时除外）。
- **验证命令**：
  `make qe && make s7-plugin && nm -D plugins/s7/s7bridge.so | grep __qe_module_init`
- **验收清单**：
  - [ ] `make qe && make s7-plugin` 0 警告编译通过
  - [ ] `s7.o` 独立缓存，touch `qe_s7.c` 后重编 < 2s
  - [ ] `nm -D plugins/s7/s7bridge.so` 不含 `main` 符号且包含 `__qe_module_init`
  - [ ] `tests/s7/run.sh` 跑通一个 `00_smoke.qe` 冒烟用例

---

### Wave 1 — Agent A：`wt-s7-runtime`（L0 运行时、报错、TTY `C-g` 与 CLI）
- **目标**：把 L0 引擎打磨到生产级稳定，彻底解决错误捕获、TTY 污染、`C-g` 中断、重入与销毁问题。
- **独占文件**：`plugins/s7/qe_s7.c`、`tests/s7/cases/01_*` ~ `03_*`
- **禁止改动**：`qe_s7_internal.h`、`qe_s7_cmd.c`、`qe_s7_prim.c`、`qe.h`、`qe.c`
- **详细技术要求**：
  1. **懒加载与 ABI 检查**：
     - `__qe_module_init(QEmacsState *qs)`：校验 `strcmp(str_version, QE_VERSION) == 0`，否则调 `qe_put_error` 返回 `-1`；初始化 `QES7State` 的 `abi_magic` 和尺寸字段；注册命令（`s7-load`, `s7-eval`, `s7-eval-region`, `s7-eval-buffer`, `s7-eval-last-sexp`）、变量（`s7-eval-timeout-ms`, `s7-auto-load-core`）、CLI 选项（`--s7-load`, `--s7-eval`）；调用 `qe_s7_hooks_init(qs)` 和 `qe_s7_repl_init(qs)`。
     - `qe_s7_ensure_init(QEmacsState *qs)`：调用 `s7_init()`；初始化 GC 保护 `hash-table`；安装 `s7_open_output_function` 端口重定向 `stdout`/`stderr`；按 `:` 逆序拆解 `qs->res_path` 调 `s7_add_to_load_path`；调用 `qe_s7_register_cmd_primitives` / `editor_primitives` / `hook_primitives`；若 `auto_load_core` 非 0，用 `qe_find_resource_file(qs, ..., "qe-core.scm")` 加载标准库。
  2. **零补丁错误处理**：
     - 用 `s7_call_with_catch(sc, s7_t(sc), thunk, c_err_handler)` 包裹所有 `eval_string` / `load_file` / `call_proc`；
     - `c_err_handler` 中从 `(owlet)` 提取 `error-file` 与 `error-line`，用 `"s7: "` 前缀调用 `qe_s7_report_error` → `put_error`（进 `*errors*` 与 `*messages*`），并把 `s7_stacktrace(sc)` 追加写入 `*errors*` buffer；
     - 在非 REPL 模式下，若 `out_buf` / `err_buf` 有内容，同步记录到 `*messages*`（`qe_new_buffer(qs, "*messages*", BC_REUSE | BF_UTF8)`），绝对禁止写进进程 `stdout`/`stderr`。
  3. **`C-g` 中断 + `SIGINT` + 超时**：
     - 实现 `qe_s7_check_interrupt(sc)` 并注册为 `s7_set_begin_hook` 回调；
     - 利用 `qe__fast_test_event_poll_flag`（`qe.c:11020`）+ `150ms` 宽限期 + `qe__is_user_input_pending()`（`tty.c:740`）；当 `qs->screen->dpy.name` 为 `"tty"` 时非阻塞读 1 字节，识别 `0x07`（非 `0x07` 用 `qe_unget_key` 归还）；
     - 求值外层安装临时 `SIGINT` handler（`sigaction`，无 `SA_RESTART` 或只置 `sig_atomic_t` flag），结束恢复原 handler；
     - 检查 `eval_timeout_ms`，超时设置 `interrupted = 2` 并 `s7_quit(sc)`。
  4. **交互命令**：
     - `s7-eval`：支持前缀参数 `C-u`（`argval > 0`），有前缀参数时在只读检查后将结果文本插入 buffer（对齐 `qescript.c:1330`），否则 `put_status(s, "-> %s", ...)`；
     - `s7-eval-region` / `s7-eval-buffer`（支持前缀参数替换选区，传 `s->b->filename` 或 `s->b->name` 作文件名定位行号）；
     - `s7-eval-last-sexp`（从 `s->offset` 向前扫描平衡括号和字符串/注释边界提取前一个完整 S-exp 求值）；
     - `--s7-load` / `--s7-eval` CLI 排队队列：由于 `qe_parse_command_line` 在窗口/配置或屏幕初始化阶段，把 CLI 求值项推入静态队列，在首次 `s7-*` 命令或通过 `url_register_bottom_half` 触发执行（注意：或提示用户推荐用 `+load` / `+eval` 按参数序执行）。
  5. **资源回收**：实现 `qe_s7_shutdown` 并绑定 `qe_module_exit` + `__attribute__((destructor))`，释放 `DynBuf`、调用各子模块 `*_shutdown`、调用 `s7_free(sc)`。
- **独立验证与用例**：
  - `01_basic.qe`：基础算术、尾递归、`s7-eval`、`s7-eval-buffer`、多文件 `load` 走 `*load-path*`
  - `02_errors.qe`：语法错、未定义符号、`(car 5)`、`(display "noise")`；断言 stderr 为空、`*errors*` 包含 `file:line: s7:`、错误之后后续 `s7-eval` 仍正常执行
  - `03_interrupt_timeout.qe`：`s7-eval-timeout-ms = 100` 下跑 `(do ((i 0 (+ i 1))) ((>= i 50000000)) (begin i))`，断言快速被中断且编辑器正常退出；测试 `eval_depth` 递归上限报错
- **验收清单**：
  - [ ] 任意 s7 错误不写 stderr、不污染终端，完整行号与栈进 `*errors*`
  - [ ] `eval_depth >= 16` 安全中止
  - [ ] 死循环可被 `s7-eval-timeout-ms` 和 `SIGINT` 干净打断
  - [ ] `./qe --free-everything` 退出无崩溃

---

### Wave 1 — Agent B：`wt-s7-cmd`（L1 泛型命令桥与反向命令注册）
- **目标**：打通 QEmacs 命令系统的双向调用通道，并修补 `qescript` 历史上的静默键位失败坑。
- **独占文件**：`plugins/s7/qe_s7_cmd.c`、`tests/s7/cases/04_*` ~ `06_*`
- **禁止改动**：`qe_s7_internal.h`、`qe_s7.c`、`qe_s7_prim.c`、`qe.h`、`qe.c`
- **详细技术要求**：
  1. **`(qe-cmd name . args)`**：
     - `name` 接受 string 或 symbol；查 `qe_find_cmd(qs, name)`，不存在抛 `'unknown-command`；
     - 循环剥离 `d->spec` 前缀 `*`（`check_read_only(s)`，失败抛 `'read-only-buffer`）和 `#`（检查 `WF_POPUP | WF_MINIBUF`，失败抛 `'invalid-window`）；
     - 完整 `parse_arg` 循环支持全部 13 个 code letter，遵循默认值表与 `'q'` 取反（`qescript.c:1179-1227`）；
     - 必填参数缺失或多余实参抛 `s7_wrong_number_of_args_error`；
     - 字符串实参用 `qe_strdup` 拷贝传给 `call_func`，调用后释放；维护 `qs->this_cmd_func`/`last_cmd_func`/`ec.function`；调用后 `qe_check_window(qs, &s)`。
  2. **`(qe-define-command name proc [doc] [spec] [keys] [mode])`**：
     - 校验 `name`（禁止覆盖非本插件注册的内置 C 命令，或提示报错 `'command-exists`）；
     - 校验 `proc` 为 `s7_is_procedure`；
     - 解析用户 `spec`（允许 `*`/`#` 前缀，加至多 2 个用户参数 `n`/`N`/`p`/`P`/`q`/`s`/`d`/`m`/`e`/`z`/`k`），末尾自动拼接 `'v'`；映射为 `CMD_ESi` / `CMD_ESii` / `CMD_ESsi` / `CMD_ESiii` / `CMD_ESsii` / `CMD_ESssi` 之一，对应 6 个静态 C trampoline 函数；
     - 构造 `CmdDef`（`name` 按 `"name\0\0"` 分配，`spec` 按 `"spec\0doc\0"` 分配，使用 `qe_register_commands(qs, mode_ptr, def, -1)` 动态登记）；
     - 将 `proc` 通过 `qe_s7_gc_hold` 持久化，支持同名命令热重载（同签名原地更新 `gc_id` 与 `doc`，跨签名更新 `def->spec`/`def->sig`/`def->action` 并释放旧 `gc_id`）；
     - 若提供 `keys`，顺带调用绑定逻辑绑定到全局或 `mode`；
     - `qe_s7_cmd_shutdown` 时释放表内所有 `gc_id`（注意 `CmdDef` 内存若交由 `qs->cmd_array[i].allocated = 1` 托管，不可与 `qe.c:12994` 重复释放！只在表里释放 `gc_id` 即可）。
  3. **键位原语**：
     - `(qe-bind keys cmd [mode-name])`：根据可选 `mode-name` 定位 `&qs->first_key` 或 `&m->first_key`；`qe_register_bindings` 返回 `-2` 抛 `'invalid-key`，`-3` 抛 `'unknown-command`，`-1` 抛 `'unknown-mode`；
     - `(qe-unbind keys [mode-name])`：用 `strtokeys` + `do_unset_key` 解绑（若针对任意 `mode-name` 需注意 `do_unset_key` 只看 `s->mode`，可暂时仅支持全局或当前模式，或在 `qe_s7_cmd.c` 中用 `qe_register_bindings` 同族的公共接口——核查确认：`qe_unregister_binding` 在 `qe.c` 是 `static`，因此对非当前 mode 解绑需在注释说明或请 `wt-core-hooks` 导出，当前只需支持当前窗口局部与全局即完全够用，调用 `do_unset_key(s, keystr, local)`）；
     - `(qe-key-binding keys [mode-name])`：用 `strtokeys`（已导出）+ `qe_find_current_binding`（已导出）返回绑定命令名字符串，未绑定返回 `#f`。
- **独立验证与用例**：
  - `04_cmd_bridge.qe`：测试 `(qe-cmd "insert-char" 65)`（默认 repeat=1）、`(qe-cmd "backward-char" 2)`（`'q'` 取反）、缺参数/多余参数/只读 buffer 报错
  - `05_define_command.qe`：定义 0 参、1 int 参（`"p"`）、1 string 参（`"s{Text: }"`）Scheme 命令，通过 `qe-cmd` 和 `do_execute_command` 调用，并测试同名重定义覆盖行为
  - `06_keybindings.qe`：测试 `qe-bind` 成功、`qe-key-binding` 回查、`qe-unbind` 解除、`qe-bind` 拼错命令名不再静默而是报错
- **验收清单**：
  - [ ] `(qe-cmd "backward-char" 3)` 与 `(qe-cmd "insert-char" 65)` 行为完全对齐 `qescript`
  - [ ] `(qe-define-command ...)` 注册的命令出现在 `M-x` 补全列表中，支持重复定义不泄漏
  - [ ] `qe-bind` 拼错按键或命令名立即显式报错

---

### Wave 1 — Agent C：`wt-s7-prim`（L2 编辑器核心原语）
- **目标**：实现高效、内存安全、编码安全、GC 安全的 ~34 个核心编辑/搜索/变量/UI/异步原语。
- **独占文件**：`plugins/s7/qe_s7_prim.c`、`tests/s7/cases/07_*` ~ `09_*`
- **禁止改动**：`qe_s7_internal.h`、`qe_s7.c`、`qe_s7_cmd.c`、`qe.h`、`qe.c`
- **详细技术要求**：
  1. **通用防线**：
     - 每个原语入口调 `qe_s7_check_interrupt(sc)`；
     - 每个写入原语先调 `check_read_only(s)`，若只读抛 `'read-only-buffer`（不再只靠 `put_error` 静默返回）；
     - 跨 C 调用（如 `qe_load_file` / `qe_with_buffer`）后重新校验 `qe_check_window` / `qe_check_buffer`。
  2. **完整原语实现（见第 6 节总表 A–F 除 Hook 外的全部条目）**：
     - **位置类**：`(qe-point)`、`(qe-point-max)`、`(qe-goto-char pos)`、`(qe-mark)`、`(qe-set-mark [pos])`、`(qe-line-number [pos])`（1-based，`eb_get_pos` 返回值 + 1）、`(qe-column-number [pos])`（0-based）、`(qe-bol [pos])`、`(qe-eol [pos])`、`(qe-goto-line line [col])`、`(qe-char-after [pos])`（EOF 返回 `#f`）。
     - **文本类**：`(qe-buffer-string [start end])`（必须先调 `eb_get_region_content_size` 再调 `eb_get_region_contents` + `s7_make_string_with_length`）、`(qe-insert str ...)`（支持多参数依次插入，`eb_insert_utf8_buf` 返回字节数累加更新 `s->offset`）、`(qe-delete-region a b)`（排序 clamp 后调 `eb_delete_range`，同步修正 `s->offset`：`if (s->offset >= b) s->offset -= (b - a); else if (s->offset > a) s->offset = a;`）、`(qe-replace-string from to [delimited])`（调 `do_replace_string`）。
     - **搜索与正则**：
       - `(qe-search-forward str [bound] [no-move])`：从 `s->offset` 到 `bound`（默认 `b->total_size`）按 `eb_match_str_utf8`（步进 `eb_next` + 定期检查中断）扫描，返回 `(start . end)` 或 `#f`；
       - `(qe-re-search-forward pattern [bound] [flags])`：提取搜索区间 UTF-8 字符串，用 `lre_compile` 编译（编译失败抛 `'invalid-regexp` 并释放错误串），`lre_exec` 匹配，把 UTF-8 偏移换算回 buffer 偏移，返回 `(match-start match-end (g1-s . g1-e) ...)` 或 `#f`（并处理空匹配推进防止死循环）。
     - **Buffer / Window / 文件**：
       - `(qe-buffer-name)`、`(qe-buffer-file-name)`、`(qe-buffer-modified?)`、`(qe-read-only?)`、`(qe-buffer-list [include-sys])`、`(qe-switch-buffer name)`、`(qe-get-buffer-create name)`、`(qe-kill-buffer [name] [force])`、`(qe-find-file path)`、`(qe-save-buffer)`、`(qe-write-file path)`；
       - `(qe-with-buffer name thunk)`：查找或创建目标 buffer（若当前无隐藏上下文，利用 `qe_new_window(b, 0, 0, 80, 25, WF_HIDDEN)` 创建临时隐藏窗口 + `dynamic-wind` 保证无论 `thunk` 是否出错都在退出时恢复 `qs->active_window` 并 `edit_close(&tmp_win)`，**零屏幕闪烁**）。
     - **Mode / 变量 / 样式 / UI**：
       - `(qe-mode)`、`(qe-set-mode name)`、`(qe-get-var name)`、`(qe-set-var name val)`（检查 `qe_set_variable` 返回 `VAR_READONLY` / `VAR_INVALID` 时返回 `#f` 或抛错，不静默）、`(qe-set-style style prop val)`、`(qe-define-color name val)`、`(qe-message str)`、`(qe-report-error str)`（统一 `"s7: "` 前缀）、`(qe-redraw)`（`edit_invalidate(s, 0); do_refresh(s);`）。
     - **异步与外部交互（Stage 2 原语也可随本批一次做完或留基础）**：
       - `(qe-add-timer ms proc)` / `(qe-cancel-timer id)`：封装 `url_add_timer` / `url_kill_timer`，管理活跃定时器链表，回调中通过 `qe_s7_call_proc` 执行并重绘，`qe_s7_prim_shutdown` 自动清理未取消的定时器；
       - `(qe-read-string prompt cb [init] [completion] [hist])`：封装 `minibuffer_edit`，无论提交或取消（`buf == NULL` → 传 `#f`）均释放 `gc_id`；
       - `(qe-shell-command cmd)` / `(qe-yank-text [index])`。
- **独立验证与用例**：
  - `07_buffer_utf8_ro.qe`：UTF-8 中文插入/读取长度、CRLF 夹具读取、只读 buffer 写入报错、`(qe-with-buffer ...)` 不切换前台 buffer 写入日志再切回
  - `08_search_regex.qe`：`qe-search-forward`、`qe-re-search-forward` 捕获组、`qe-replace-string`（确认不卡键盘）
  - `09_vars_mode_ui.qe`：读写用户变量与内置变量、写只读变量（如 `screen-width`）返回 `#f` 不静默成功、`qe-mode`/`qe-set-mode`、timer 延迟回调改写 buffer（`tests/s7/cases` 中可用命令行短等待或 unit verify）
- **验收清单**：
  - [ ] 所有读写原语通过 UTF-8、中文多字节、空 buffer、越界 clamp 测试
  - [ ] `(qe-with-buffer ...)` 在 `thunk` 抛错时仍能正确销毁临时窗口并恢复 `active_window`
  - [ ] `qe_s7_prim_shutdown` 释放所有活跃 timer 且无悬垂回调

---

### Wave 1 — Agent D：`wt-core-hooks`（核心 Hook 扩展点 + `scheme_keywords`）
- **目标**：为 QEmacs 核心增加轻量级、语言无关的 Hook 机制与配置加载器注册接口，并顺手补齐 Scheme 语法高亮关键词。
- **独占文件**：`qe.h`、`qe.c`、`lang/lisp.c`
- **禁止改动**：`plugins/s7/*`、`tests/s7/*`、`x11.c`、`Makefile`
- **详细技术要求**：
  1. 在 `qe.h` 按第 3.3 节冻结契约加入 `QEHookId`、`QEHookFunc`、`qe_add_hook`、`qe_remove_hook`、`qe_run_hooks`、`QEConfigLoaderFunc`、`qe_register_config_loader`。
  2. 在 `QEmacsState` 结构体末尾（尽量放在末尾降低 ABI 偏移冲击，方便后续排查）添加固定大小指针链表头：
     - `struct QEHookEntry *hooks[QE_HOOK_NB];`
     - `struct QEConfigLoaderEntry *config_loaders;`
     注意在 `qe.c:main()` 的 `free_everything` 块释放这两个链表。
  3. **4 处精确 Hook 挂载点**：
     - `QE_HOOK_BEFORE_SAVE`：`do_save_buffer()`（`qe.c:9994`）中 `if (qe_check_buffer_file(...) == CBF_PROMPT) return;` 之后、`if (!s->b->modified)` 判断之前（或仅当 `s->b->modified` 时触发？**建议**：在 `do_save_buffer` 检查 `BF_READONLY`/`CBF_PROMPT` 之后、`!s->b->modified` 判断之前执行 `before-save`，以便 hook 若有修改可直接落盘；执行完 hook 后重新校验 `qe_check_window(qs, &s)` 和 `s->b`）；
     - `QE_HOOK_AFTER_SAVE`：`do_save_buffer()`（`qe.c:10004`）中 `eb_save_buffer(s->b)` 返回值 `nb >= 0` 时调用 `qe_run_hooks(s, QE_HOOK_AFTER_SAVE)`，同时在 `do_save:` 分支（`qe.c:10070`）`eb_save_buffer(b) >= 0` 后补充调用；
     - `QE_HOOK_AFTER_MODE_CHANGE`：`edit_set_mode()`（`qe.c:3102`）`generic_save_window_data(s);` 之后，仅当 `m != NULL && !(s->flags & (WF_MINIBUF | WF_POPUP))` 时调用 `qe_run_hooks(s, QE_HOOK_AFTER_MODE_CHANGE)`；
     - `QE_HOOK_AFTER_LOAD_FILE`：`qe_load_file()`（`qe.c:9775` 与 `qe.c:9833`）在 `do_load_qerc(...)` 之后调用。
  4. **Config Loader 分发**：
     - `parse_config_file`（`qe.c` / `qescript.c`）前加扩展名检查或封装 `qe_dispatch_config_file(EditState *s, const char *filename, int restricted)`；
     - `do_load_config_file(e, NULL)` 保持加载 `config`，若找到已注册 loader（如 `.scm`），进一步从 `qs->res_path` 查找 `init.scm` 并调对应 loader（`restricted = 0`）；
     - `do_load_qerc(e, filename)` 每层目录同时探测 `.qerc` 与 `.qerc.<ext>`（如 `.qerc.scm`，传入 `restricted = 1`）；
     - `+load FILE`（`qe.c:12895`）按文件扩展名自动分派到已注册 loader（无匹配时回落原 `parse_config_file`）。
     - **安全性**：`qe_run_hooks` 遍历前先拷贝快照或支持遍历期安全删除节点（避免某 hook 自身调用 `qe_remove_hook` 导致链表野指针）。
  5. **补齐 `lang/lisp.c` 的 `scheme_keywords`**（`lang/lisp.c:140-142`）：
     - 填入 R5RS/R7RS/s7 关键字：`define|define*|define-macro|define-macro*|define-constant|define-expansion|lambda|lambda*|let|let*|letrec|letrec*|let-temporarily|if|cond|case|and|or|when|unless|begin|do|set!|quote|quasiquote|unquote|unquote-splicing|catch|throw|dynamic-wind|call/cc|call-with-current-continuation|call-with-values|values|apply|eval|load|require|provide|inlet|sublet|curlet|rootlet|owlet|outlet|varlet|with-let|else|=>|`
- **独立验证命令**：
  `make qe && make tqe && ./qe -nw -q --free-everything +eval 'exit_qemacs()' </dev/null`
  同时验证 `tqe`（`CONFIG_TINY`）依然正常编译运行且体积无异常膨胀，检查 `scheme_mode` 高亮无编译警告。
- **验收清单**：
  - [ ] `make qe` 与 `make tqe` 均 0 warning 通过
  - [ ] `nm -D ./qe` 包含 `qe_add_hook`, `qe_remove_hook`, `qe_run_hooks`, `qe_register_config_loader`
  - [ ] 原有 `qescript` 行为（`config`, `.qerc`, `+load *.qe`, `-q`）100% 不变
  - [ ] 打开 `.scm` 文件触发 `Scheme` 模式高亮关键字生效

---

### Sync Point 1：集成合并与 Wave 1 全量联调
- **合入顺序**：`wt-core-hooks` (D) → `wt-s7-runtime` (A) → `wt-s7-cmd` (B) → `wt-s7-prim` (C)。
- **为什么按此顺序**：D 扩展了 `qe.h`（其他插件可能重编时用到新 `QEmacsState` 尺寸），A 给出 `qe_s7.c` 核心运行时，B 和 C 各自只改独立 `.c` 文件和编号隔离的测试用例。
- **验证命令**：
  `make clean && make qe && make tqe && make s7-plugin && make test-s7`
- **通过标准**：用例 `00` ~ `09` 全部绿色通过，stderr 为空，`--free-everything` 正常退出。

---

### Wave 2 — Agent E：`wt-s7-repl`（`*scheme*` 交互式 REPL + PTY 测试）
- **目标**：提供可媲美 Emacs Geiser / IELM 的轻量 `*scheme*` 交互式缓冲区，并建设真实 TTY 端到端 PTY 测试。
- **独占文件**：`plugins/s7/qe_s7_repl.c`、`tests/s7/test_pty.py`
- **禁止改动**：`qe_s7.c`、`qe_s7_cmd.c`、`qe_s7_prim.c`、`qe_s7_hooks.c`、`qe-core.scm`、`S7_SCHEME.md`
- **详细技术要求**：
  1. 定义 `ModeDef scheme_repl_mode`（`name = "Scheme-REPL"`，`buffer_instance_size = sizeof(S7ReplState)`，`fallback = &scheme_mode`）：
     - `S7ReplState` 保存 `int input_start;`（通过 `eb_add_callback(b, eb_offset_callback, &st->input_start, 0)` 跟踪文本插入删除）和 `int history_pos;`；
     - 命令 `M-x scheme-repl`：查找或创建 `*scheme*` buffer（如不在当前显示则分屏打开 `do_find_file_other_window` 同款或 `qe_split_window` + `switch_to_buffer`），初始化提示符 `s7> ` 并移动光标至末尾。
  2. 专属键位绑定（仅在 `scheme_repl_mode` 局部键表）：
     - `RET` (`s7-repl-send`)：若光标在 `input_start` 之前，把所在行复制到输入区末尾；否则检查 `[input_start, b->total_size)` 括号与字符串/注释是否配平——未闭合则插入换行与缩进，闭合则推入 `qe_get_history(qs, "s7-repl")`，设 `st->repl_buf = b`，调用 `qe_s7_eval_string`，将输出（stdout 用普通样式、返回值用 `QE_STYLE_NUMBER`/`QE_STYLE_STRING`、错误用 `QE_STYLE_ERROR`）追加并打印新提示符 `s7> `，更新 `input_start`；
     - `DEL` / `backspace` (`s7-repl-backward-delete`)：拒绝删除 `input_start` 之前的提示符和历史输出；
     - `C-a` (`s7-repl-bol`)：位于输入区时跳到 `input_start`，已在 `input_start` 时再按跳到物理行首；
     - `M-p` / `M-n` (`s7-repl-prev-history` / `next-history`)：替换为历史命令；
     - `C-c C-l` (`s7-repl-clear`)：清空历史输出只留当前提示符；
     - `C-c C-d` (`s7-repl-doc`)：对光标下符号调 `(documentation 'sym)` 在状态栏/REPL 显示签名说明。
  3. 编写 `tests/s7/test_pty.py`（纯 Python `pty` + `select`，无第三方依赖）：
     - 用例 1：**真实 TTY 原始模式下按 `\x07`（`C-g`）**中断正在运行的 `(do ((i 0 (+ i 1))) (#f) (begin i))`，验证编辑会话存活且后续键盘输入依然响应；
     - 用例 2：打开 `M-x scheme-repl`，输入多行 `(define (sq x)\n(* x x))`、`(sq 9)`、`(display "hello\n")`、报错 `(car 5)`、`M-p` 历史回溯，校验缓冲区内容和状态。
- **独立验证命令**：
  `make s7-plugin && python3 tests/s7/test_pty.py`
- **验收清单**：
  - [ ] 多行 S-exp 自动延续换行，闭合后求值
  - [ ] `input_start` 之前的提示符受到保护不被误删
  - [ ] `test_pty.py` 的真实 TTY `C-g` 中断与 REPL 交互全部通过

---

### Wave 2 — Agent F：`wt-s7-hooks-config`（Scheme Hook 绑定 + 原生 `.scm` 配置 + 受限 `.qerc.scm`）
- **目标**：打通 Stage 3 Scheme Hook 与 Stage 4 原生 `.scm` 配置入口。
- **独占文件**：`plugins/s7/qe_s7_hooks.c`、`tests/s7/cases/10_*` ~ `11_*`
- **禁止改动**：`qe_s7.c`、`qe_s7_cmd.c`、`qe_s7_prim.c`、`qe_s7_repl.c`、`qe-core.scm`、`S7_SCHEME.md`
- **详细技术要求**：
  1. **Hook 桥接**：
     - 映射表将 Symbol `'before-save`、`'after-save`、`'after-mode-change`、`'after-load-file` 绑定到 `QE_HOOK_*`；
     - 实现并注册 `(qe-add-hook hook-sym proc [append?])`、`(qe-remove-hook hook-sym proc)`、`(qe-hooks hook-sym)`；
     - 懒挂接：仅当某个 `QEHookId` 首次添加 Scheme 回调时，才调用 `qe_add_hook(qs, id, c_hook_trampoline, ...)`，避免无 hook 时产生额外调用；
     - 安全隔离：C trampoline 遍历当前注册回调快照，每次调用包裹 `qe_s7_call_proc`，**单个回调报错不影响后续回调或阻止用户保存文件**；执行中检测 `qe_check_window`。
  2. **原生配置加载器**：
     - `qe_s7_hooks_init` 调用 `qe_register_config_loader(qs, "scm", s7_config_loader)`；
     - 当 `restricted == 0`（`~/.qe/init.scm`、`+load foo.scm`）：在常规 rootlet 中调用 `qe_s7_load_file(s, filename, NULL)`；
     - 当 `restricted == 1`（`.qerc.scm`）：构建或缓存一个基于 `s7_inlet` 的受限环境 `qerc_env`，仅注入白名单符号：基础纯函数（`+ - * / < <= > >= = eq? equal? list car cdr map filter string-append ...`、`define`、`if`、`cond`、`let`、`begin`）以及安全配置原语（`qe-get-var`、`qe-set-var`、`qe-set-mode`、`qe-mode`、`qe-bind`、`qe-set-style`、`qe-define-color`、`qe-message`、`qe-add-hook`）；**明确禁止**注入 `open-output-file`、`system`、`qe-shell-command`、`qe-delete-region`、`qe-insert`、`qe-kill-buffer`、`qe-cmd` 等危险/破坏性原语。
- **独立验证与用例**：
  - `10_hooks.qe`：注册 `before-save` 清理行尾空格、注册 `after-save` 向 `*log*` 写入保存记录、打开 `.c` 文件触发 `after-mode-change` 自动设 `tab-width = 2`
  - `11_native_config_qerc.sh`（或 `.qe` 驱动）：① 不放 `~/.qe/config` 仅放 `~/.qe/init.scm` 验证启动自动生效；② `+load cases/11_helper.scm` 验证无需 `qescript` 包装直接运行 `.scm`；③ 在项目目录放 `.qerc.scm`，验证白名单配置生效且尝试调用 `(qe-delete-region 0 1)` 或 `(open-output-file ...)` 被拦截报错
- **验收清单**：
  - [ ] Hook 回调报错不崩溃、不阻断保存流程
  - [ ] `~/.qe/init.scm` 与 `+load *.scm` 无需 `qescript` bootstrap 直接工作
  - [ ] `.qerc.scm` 白名单限制生效，文档和注释明确标明"非对抗级沙箱"

---

### Wave 2 — Agent G：`wt-s7-stdlib-docs`（L3 标准库 `qe-core.scm` + `S7_SCHEME.md` + 综合用例）
- **目标**：提供地道、优雅的 Scheme 编程体验、完整用户/开发者文档和综合 E2E 示例。
- **独占文件**：`plugins/s7/lib/qe-core.scm`、`S7_SCHEME.md`、`plugins/Makefile`、`tests/s7/cases/12_*`
- **禁止改动**：`plugins/s7/qe_s7_*.c`、`qe.h`、`qe.c`
- **详细技术要求**：
  1. **`plugins/s7/lib/qe-core.scm`**：
     - 控制宏（基于 s7 `define-macro` + `dynamic-wind`）：
       - `(save-excursion body ...)`：保存当前 `(qe-buffer-name)`、`(qe-point)`、`(qe-mark)`，异常或正常退出时 `dynamic-wind` 恢复；
       - `(with-current-buffer name body ...)`：包一层 `(qe-with-buffer name (lambda () body ...))`；
       - `(define-command (name args...) [doc] [#:spec s] [#:keys k] [#:mode m] body ...)`：展开为对 `qe-define-command` 的调用；
       - `(when-mode mode-name body ...)`：注册 `'after-mode-change` hook 条件执行。
     - 配置 DSL：`global-set-key`、`local-set-key`、`set-var!`、`get-var`、`set-style!`、`define-color!`、`add-hook!`、`remove-hook!`；
     - 无冲突短别名：`point`、`point-max`、`goto-char`、`mark`、`set-mark!`、`bol`、`eol`、`goto-line`、`line-number`、`column-number`、`char-after`、`buffer-string`、`insert`、`delete-region`、`replace-string`、`search-forward`、`re-search-forward`、`buffer-name`、`buffer-file-name`、`buffer-modified?`、`read-only?`、`buffer-list`、`switch-buffer`、`find-file`、`save-buffer`、`write-file`、`mode`、`set-mode!`、`redraw`、`message`；
     - **严禁覆盖**：`load`、`error`、`read`、`write`、`delete` 保持 s7 原意。
  2. **`S7_SCHEME.md`**（对齐 `TREESITTER.md` 风格）：
     - 构建与安装（`make s7-plugin && make install-s7-plugin`）
     - 快速开始（`~/.qe/init.scm` 完整模板、`M-x scheme-repl`、CLI `+load` / `--s7-load`）
     - API 速查表（C 原语 + `qe-core.scm` 宏与别名 + Hook 名单）
     - 已知限制与约定（无 `syntax-rules` 请用 `define-macro`、单表达式死循环不触发 `begin_hook`、单线程阻塞提示、`.qerc.scm` 白名单边界、无 X11 支持说明）
  3. **`plugins/Makefile`**：保留 `my_plugin.so` 示例，增加说明或转发注释指向 `plugins/s7/Makefile`。
  4. **`tests/s7/cases/12_stdlib_e2e.*`**：用纯 `qe-core.scm` DSL 编写一个真实的多功能小插件（例如：定义 `insert-box-comment` 命令 + `save-excursion` 自动格式化选区 + `before-save` 钩子），通过 `qe` 端到端验证。
- **独立验证命令**：
  `make s7-plugin && bash tests/s7/run.sh 12`
- **验收清单**：
  - [ ] `qe-core.scm` 加载后不污染 R5RS/s7 核心符号（验证 `(car (list 1 2))`、`(error 'test "ok")`、`(load ...)` 均按 s7 原生工作）
  - [ ] `save-excursion` 在内部抛错时仍正确恢复 point/mark/buffer
  - [ ] `S7_SCHEME.md` 覆盖全部真实存在的命令、变量和原语

---

### Sync Point 2：最终集成、全量回归与可选静态构建收尾
- **合入顺序**：`wt-hooks-config` (F) → `wt-repl` (E) → `wt-stdlib-docs` (G)。
- **全量回归门禁**：
  1. `make clean && make qe && make tqe && make s7-plugin`（0 error，新文件 0 warning）
  2. `make test-s7`（全部 `00` ~ `12` headless 用例通过，stderr 全空）
  3. `python3 tests/s7/test_pty.py`（TTY `C-g` 与 `*scheme*` REPL 全部通过）
  4. `./qe -nw -q --free-everything +load tests/s7/cases/05_define_command.qe </dev/null`（验证退出清理路径）
- **可选收尾（按决策 3 执行）**：若需支持无动态加载环境，在 `configure` / `Makefile` 增加 `--enable-s7`（默认关闭，`tqe` 下禁用），把 `plugins/s7/qe_s7*.o` 与 `plugins/s7/vendor/s7.o` 直接编入 `qe` 并在 `qe_core_modules` 注册初始化。

---

## 6. API 暴露面完整总表

### 6.1 C 原语（L1 + L2，共 51 个，全部 `qe-` 前缀）

#### A. 光标、行与字符（11 个）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-point` | `(qe-point)` | 当前字节 offset（`0 .. total_size`） |
| `qe-point-max` | `(qe-point-max)` | `s->b->total_size` |
| `qe-goto-char` | `(qe-goto-char pos)` | clamp 后设 `s->offset`，返回新位置 |
| `qe-mark` | `(qe-mark)` | `s->b->mark` |
| `qe-set-mark` | `(qe-set-mark [pos])` | 设 mark（默认当前 point），返回新 mark |
| `qe-line-number` | `(qe-line-number [pos])` | **1-based** 行号（`eb_get_pos` + 1） |
| `qe-column-number` | `(qe-column-number [pos])` | 0-based 字符列号 |
| `qe-bol` | `(qe-bol [pos])` | 返回行首 offset（纯查询，不移动 point） |
| `qe-eol` | `(qe-eol [pos])` | 返回行尾 offset（纯查询，不移动 point） |
| `qe-goto-line` | `(qe-goto-line line [col])` | 1-based 行跳转，返回新 point |
| `qe-char-after` | `(qe-char-after [pos])` | Unicode 码点整数，EOF 返回 `#f` |

#### B. 文本读写与搜索（6 个）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-buffer-string` | `(qe-buffer-string [start end])` | UTF-8 二进制安全字符串 |
| `qe-insert` | `(qe-insert str ...)` | 只读保护；变参拼接插入；更新并返回新 point |
| `qe-delete-region` | `(qe-delete-region start end)` | 只读保护；删除 `[start, end)` 并修正 `s->offset`；返回删除字节数 |
| `qe-replace-string` | `(qe-replace-string from to [delimited])` | 调 `do_replace_string` 非交互替换 |
| `qe-search-forward` | `(qe-search-forward str [bound] [no-move])` | 返回 `(start . end)` 或 `#f` |
| `qe-re-search-forward` | `(qe-re-search-forward pat [bound] [flags])` | 基于 `lre_compile`/`lre_exec`；返回 `(start end (g1s . g1e) ...)` 或 `#f` |

#### C. Buffer 与 Window（12 个）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-buffer-name` | `(qe-buffer-name)` | `s->b->name` |
| `qe-buffer-file-name` | `(qe-buffer-file-name)` | `s->b->filename` 或 `#f` |
| `qe-buffer-modified?` | `(qe-buffer-modified?)` | 布尔 |
| `qe-read-only?` | `(qe-read-only?)` | `s->b->flags & BF_READONLY` |
| `qe-buffer-list` | `(qe-buffer-list [include-sys])` | buffer 名列表（默认过滤 `BF_SYSTEM`） |
| `qe-switch-buffer` | `(qe-switch-buffer name)` | 切换成功 `#t`，不存在 `#f` |
| `qe-get-buffer-create` | `(qe-get-buffer-create name)` | 查找或新建 buffer 并返回其名称 |
| `qe-kill-buffer` | `(qe-kill-buffer [name] [force])` | 关闭指定或当前 buffer |
| `qe-find-file` | `(qe-find-file path)` | 打开文件并返回 `#t`/`#f` |
| `qe-save-buffer` | `(qe-save-buffer)` | 保存当前 buffer |
| `qe-write-file` | `(qe-write-file path)` | 另存为并返回 `#t`/`#f` |
| `qe-with-buffer` | `(qe-with-buffer name thunk)` | 用 `WF_HIDDEN` 临时窗口切上下文执行 `thunk`（异常安全恢复） |

#### D. Mode、变量、样式与 UI（9 个）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-mode` | `(qe-mode)` | 当前模式名字符串 |
| `qe-set-mode` | `(qe-set-mode name)` | 切换模式，成功 `#t` 否则 `#f` |
| `qe-get-var` | `(qe-get-var name)` | 返回整数/字符串，未找到 `#f` |
| `qe-set-var` | `(qe-set-var name val)` | 只读/非法返回 `#f` 或抛错 |
| `qe-set-style` | `(qe-set-style style prop val)` | 调 `do_set_style` |
| `qe-define-color` | `(qe-define-color name val)` | 调 `do_define_color` |
| `qe-message` | `(qe-message str)` | 状态栏消息（安全 `"s7: "` 逻辑） |
| `qe-report-error` | `(qe-report-error str)` | 报错至状态栏 + `*errors*`（`"s7: "` 前缀） |
| `qe-redraw` | `(qe-redraw)` | `edit_invalidate(s, 0)` + `do_refresh(s)` |

#### E. 命令双向桥与键位（5 个）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-cmd` | `(qe-cmd name . args)` | 泛型调用全部内置命令 |
| `qe-define-command` | `(qe-define-command name proc [doc] [spec] [keys] [mode])` | 注册/热重载原生 `CmdDef` |
| `qe-bind` | `(qe-bind keys cmd [mode])` | 绑定按键（失败直接抛错不静默） |
| `qe-unbind` | `(qe-unbind keys [mode])` | 解除当前模式或全局绑定 |
| `qe-key-binding` | `(qe-key-binding keys [mode])` | 查询按键绑定命令名或 `#f` |

#### F. 异步与 Hook（8 个，含 Stage 2–3）
| 原语 | 签名 | 返回值 / 说明 |
|---|---|---|
| `qe-add-timer` | `(qe-add-timer ms proc)` | 返回 timer ID |
| `qe-cancel-timer` | `(qe-cancel-timer id)` | 取消定时器并释放 GC 引用 |
| `qe-read-string` | `(qe-read-string prompt cb [init] [comp] [hist])` | 异步 minibuffer 输入（CPS 回调） |
| `qe-shell-command` | `(qe-shell-command cmd)` | 调 `qe_run_shell_command` |
| `qe-yank-text` | `(qe-yank-text [index])` | 读取 `qs->yank_buffers` 内容 |
| `qe-add-hook` | `(qe-add-hook hook-sym proc [append?])` | Stage 3：`before-save` / `after-save` / `after-mode-change` / `after-load-file` |
| `qe-remove-hook` | `(qe-remove-hook hook-sym proc)` | 移除指定的 hook 回调 |
| `qe-hooks` | `(qe-hooks hook-sym)` | 查看指定 hook 的当前回调列表 |

### 6.2 内置交互命令与 CLI 选项
- **命令**：`M-x s7-load`、`M-x s7-eval`、`M-x s7-eval-region`、`M-x s7-eval-buffer`、`M-x s7-eval-last-sexp`、`M-x scheme-repl`
- **CLI 选项**：`--s7-load FILE`、`--s7-eval EXPR`（同时兼容 `+load FILE.scm` / `+eval ...`）

### 6.3 L3 `qe-core.scm` 宏与无冲突别名
- **宏**：`save-excursion`、`with-current-buffer`、`define-command`、`when-mode`
- **配置 DSL**：`global-set-key`、`local-set-key`、`set-var!`、`get-var`、`set-style!`、`define-color!`、`add-hook!`、`remove-hook!`
- **安全短别名**：`point`、`point-max`、`goto-char`、`mark`、`set-mark!`、`bol`、`eol`、`goto-line`、`line-number`、`column-number`、`char-after`、`buffer-string`、`insert`、`delete-region`、`replace-string`、`search-forward`、`re-search-forward`、`buffer-name`、`buffer-file-name`、`buffer-modified?`、`read-only?`、`buffer-list`、`switch-buffer`、`find-file`、`save-buffer`、`write-file`、`mode`、`set-mode!`、`redraw`、`message`

---

## 7. 构建、测试与质量门禁

### 7.1 `plugins/s7/Makefile` 参考模板

```make
QEMACS_PATH = ../..
TARGET      = s7bridge.so
VENDOR_OBJ  = vendor/s7.o
OBJS        = qe_s7.o qe_s7_cmd.o qe_s7_prim.o qe_s7_hooks.o qe_s7_repl.o

CC         ?= gcc
CFLAGS      = -O2 -Wall -Wextra -Wno-unused-parameter -fPIC -DQE_MODULE \
              -I$(QEMACS_PATH) -Ivendor -I.
S7_CFLAGS   = -O2 -fPIC -DWITH_MAIN=0 -DWITH_GMP=0 -DWITH_C_LOADER=0 \
              -DDISABLE_DEPRECATED=1
LDFLAGS     = -shared
LIBS        = -lm -ldl

all: $(TARGET)

$(VENDOR_OBJ): vendor/s7.c vendor/s7.h
	$(CC) $(S7_CFLAGS) -c -o $@ $<

%.o: %.c qe_s7_internal.h $(QEMACS_PATH)/qe.h
	$(CC) $(CFLAGS) -c -o $@ $<

$(TARGET): $(OBJS) $(VENDOR_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(VENDOR_OBJ) $(LIBS)

install: $(TARGET)
	install -d $(HOME)/.qe
	install -s -m 644 $(TARGET) $(HOME)/.qe/$(TARGET)
	install -m 644 lib/qe-core.scm $(HOME)/.qe/qe-core.scm

clean:
	rm -f $(OBJS) $(TARGET)

distclean: clean
	rm -f $(VENDOR_OBJ)
```

### 7.2 根 `Makefile` 新增快捷目标
在根 `Makefile` 末尾（`test:` 附近）新增：
```make
.PHONY: s7-plugin install-s7-plugin test-s7

s7-plugin: qe
	$(MAKE) -C plugins/s7

install-s7-plugin: s7-plugin
	$(MAKE) -C plugins/s7 install

test-s7: qe s7-plugin
	bash tests/s7/run.sh
```

### 7.3 测试驱动与用例规划

#### 无 TTY E2E 驱动（`tests/s7/run.sh`）
- 创建隔离临时 `HOME="$tmp/home"`，安装 `plugins/s7/s7bridge.so` 与 `plugins/s7/lib/qe-core.scm` 至 `$tmp/home/.qe/`；
- 显式调用仓库根 `./qe -nw -q "$tmp/out" +load "$case" </dev/null >"$tmp/stdout" 2>"$tmp/stderr"`；
- 三重门禁断言：
  1. 进程退出码为 `0`；
  2. `diff -u "$expected" "$tmp/out"` 完全一致；
  3. **`"$tmp/stderr"` 必须为 0 字节**（杜绝 s7 意外输出冲毁终端）；

#### 用例分片表（`tests/s7/cases/`）
| 编号 | 归属 Agent | 覆盖范围 |
|---|---|---|
| `00_smoke` | Wave 0 | 插件加载、`s7-eval` 基础插字 |
| `01_basic` | Agent A | 算术、尾递归、`s7-eval-buffer`、`*load-path*` 搜索加载 |
| `02_errors` | Agent A | 语法错、运行时错、`(display ...)` 不泄漏 stderr、`*errors*` 含行号与栈、错后恢复 |
| `03_interrupt_timeout` | Agent A | `s7-eval-timeout-ms` 中断循环、递归深度 `MAX_EVAL_DEPTH` 保护 |
| `04_cmd_bridge` | Agent B | `qe-cmd` 参数默认表、`'q'` 取反、`*`/`#` 守卫、缺参/多余参数报错 |
| `05_define_command` | Agent B | `qe-define-command` 0/1/2 参数 trampoline、M-x 执行、同名热重载 |
| `06_keybindings` | Agent B | `qe-bind`/`qe-unbind`/`qe-key-binding`、非法键/未知命令显式报错 |
| `07_buffer_utf8_ro` | Agent C | UTF-8 中文、CRLF 夹具、只读 buffer 保护、`qe-with-buffer` 异常恢复 |
| `08_search_regex` | Agent C | `qe-search-forward`、`qe-re-search-forward` 分组、`qe-replace-string` |
| `09_vars_mode_ui` | Agent C | 变量读写、只读变量返回 `#f`、`qe-mode`/`qe-set-mode`、定时器回调 |
| `10_hooks` | Agent F | `before-save`、`after-save`、`after-mode-change`、`after-load-file` 及异常隔离 |
| `11_native_config_qerc` | Agent F | 无 `~/.qe/config` 自动加载 `init.scm`、`+load *.scm`、`.qerc.scm` 白名单拦截 |
| `12_stdlib_e2e` | Agent G | `qe-core.scm` 宏与短别名端到端小插件、R5RS 核心符号不被覆盖验证 |
| `test_pty.py` | Agent E | 真实 TTY 原始模式 `\x07`（`C-g`）中断、`*scheme*` REPL 多行/历史/报错 |

---

## 8. 开工前待拍板的 3 个小决策与风险清单

### 8.1 开工前待确认决策
1. **`s7.c` / `s7.h` 是否直接 vendor 入 Git**
   - **推荐**：直接 commit 进 `plugins/s7/vendor/`（~4.2 MB，CI 与离线环境开箱即编译，版本绝对可控）。
   - 备选：不入 Git，编写 `tools/s7-fetch`（类似 `tools/tree-sitter-install`）按固定 SHA256 下载并加入 `.gitignore`。
2. **`WITH_C_LOADER` 编译开关**
   - **推荐**：保持关闭（`-DWITH_C_LOADER=0`），防止脚本在未预期路径下任意 `dlopen` 外部共享库。
3. **可选静态编入（`./configure --enable-s7`）是否纳入本轮**
   - **推荐**：先完成插件模式的全量落地与验证（Wave 0 → Sync Point 2），再决定是否需要补一个 `--enable-s7` 静态链接选项。

### 8.2 风险矩阵与应对措施

| 风险 | 影响 | 缓解措施 |
|---|---|---|
| s7 无 R5RS `syntax-rules`，仅支持 CL 风格 `define-macro` | 习惯卫生宏的用户需适配 | 在 `S7_SCHEME.md` 明确说明并在 `qe-core.scm` 提供完善的基础宏，用户不再需要自己重复造宏 |
| 单表达式尾递归死循环（`(let loop () (loop))`）或空体 `do` 不经过 `s7_set_begin_hook` | 极少数写法无法被 `C-g`/超时即时打断 | 在所有 `qe-*` 原语入口补充 `qe_s7_check_interrupt`，并在文档中写明该边界（若日后必须拦截单表达式死循环，仅需给 `vendor/s7.c` 的 `Eval:` 标签加 3 行可选宏） |
| 主线程单线程求值阻塞 | 耗时 Scheme 代码或外部同步 I/O 会卡住 UI | 耗时任务使用已提供的异步原语（`qe-shell-command` / `qe-add-timer` / `qe-read-string`） |
| `my-qemacs` 修改 `qe.h` 结构体导致旧 `.so` ABI 不匹配 | 静默内存踩踏 | `qe_s7_internal.h` 校验 `QE_VERSION` 与 `sizeof(QEmacsState)`/`sizeof(EditState)`，不一致时拒绝初始化并提示重编 `make s7-plugin` |
