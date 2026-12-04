# ido 式增量 minibuffer 补全（qemacs）

实现于 `qe.c`（`do_minibuffer_complete()` 及其周边的 `MinibufState` 助手），
新增两个全局变量（`variables.c`），全部行为由 `ido-mode` 总开关控制。
测试在 `tests/ido/`，`make test-ido`。

## 用户可见行为

| 变量 | 默认 | 作用 |
| --- | --- | --- |
| `ido-mode` | 1 | 为标了 `CF_IDO` 的补全源开启输入即过滤、候选弹窗、`C-s` / `C-r` 循环选择和唯一匹配预览。设为 0 时退回旧匹配与交互。 |
| `ido-flex` | 0 | 在打字筛选和手动弹窗中允许子序列匹配，如 `qmc` 命中 `qemacs.c`；不影响 TAB。 |

`CF_IDO` 只打给 5 个补全源：`command`(M-x)、`mode`、`buffer`(C-j b)、
`file`(find-file)、`dir`。其余 21 个源（共 26 个，含 charset/color/
color-name/style/style-name/style-attr/style-property/tag/trace/value/
variable/shellcmd/symbol/latex/sortkey/pixel-format/input/search…）走原路径不变。

行为要点：

* 输入即过滤：在 CF_IDO 源里每输入一个字符就重新枚举并刷新 `*completion*`
  弹窗（`s->offset > mb->completion_start` 时才触发；空输入不触发，
  保住 `M-x` + `C-p` 取历史的旧习惯）。
* 自动弹窗：有多个匹配时弹窗自动出现，标题显示 `Select a <name>: (shown of total)`。
  弹窗最多列 `IDO_MAX_CANDIDATES`(200) 项；文件枚举预算
  `IDO_MAX_FILE_CANDIDATES`(4000)，只用于 flex 打字路径。
  这两项上限与 caption 计数**只**用于 CF_IDO 源，其余源仍然全量列出、
  caption 保持原来的 `Select a <name>:`（不受 ido 影响）。
* 不插最长公共前缀：输入时绝不自动插入 LCP（旧行为会），只有唯一匹配时
  整串补全并关窗；零匹配时关窗并保留用户输入，且不报错。唯一匹配的补全
  被当作"预览"：输入的原文会存进 `ido_saved`，后续任何修改输入的键
  （如字符/DEL/C-d/SPC/C-y/C-p 取历史）会先还原成原文再操作，
  因此可以继续往下敲，不会被已补全的文本"吃掉"（`M-x scheme-repl`、
  `find-file qemacs.c` 都能正常逐字输入）。
* `C-n`/`C-p`（及 down/up）：弹窗可见时在候选间移动，并把候选整串内联
  显示在 minibuffer 里（"preview"）。继续输入、DEL/C-d、SPC、C-y 或 `/`
  时会先还原成用户原始输入（`ido_saved`）再做原来的操作。DEL/C-d
  仍走原来的删除语义（前缀参数进 kill ring、auto-pair）。
* `C-s` / `C-r`：预览下一项 / 上一项，走到列表末尾 / 开头时回绕；
  弹窗尚未打开时先列出候选。关闭 ido 或使用非 `CF_IDO` 源时，这两个键仍在弹窗中搜索。
* `C-o`：手动弹出当前候选（空输入或仅有一项也可以），不提交或插入候选。
  若弹窗已打开则保留当前选择。候选匹配规则与打字筛选相同。
* `RET`：弹窗里选中过候选（或高亮不在第 0 项）时，提交高亮条目；
  未选择则提交当前输入。若打字触发了唯一匹配的自动预览，`RET` 会提交该预览。
* TAB 的 "最长公共前缀 / 重复 TAB 关窗 / TAB-TAB 递归模糊搜索" 语义完全
  没变（`completion_stage` 逻辑未动，flex 不影响 TAB）。CF_IDO 源上 TAB
  的**匹配规则**跟随 ido：大小写不敏感前缀匹配，而不是旧的 glob（这是
  ido 的既定设计；`ido-mode = 0` 时才回到 glob）。
* flex：作用于打字筛选和手动弹窗。`file_complete()` 在 `cp->flex` 时用 `*` 枚举
  当前目录，再在循环里对文件名做一次大小写不敏感的子序列判定
  （`ido_flex_match()`），因此不再构造 `*c1*c2*` glob：没有 `qe_shell_match`
  的回溯爆炸，也没有 glob 元字符转义问题，与命令/缓冲区等内存源
  （`ido_match_rank()`）大小写行为一致。flex **不**打开目录递归
  （`flags |= 1` 只在非 flex 时设置）；TAB-TAB 仍旧走旧的递归模糊搜索。

## 已知特性 / 待改进

* 弹窗仍按 `list_mode` 显示，`...more...` 伪行没有实现；CF_IDO 源超过
  200 项时只显示前 200 项，caption 里给出总数（非 CF_IDO 源仍全量显示）。
* `C-v`/`M-v`（`do_minibuffer_move_bof/eof`、`scroll_up_down`）没有加
  restore：它们只在弹窗内滚动，不修改 minibuffer 输入。

## 关键实现位置

* `qe.h`：`CompleteState.flex`/`.ido`、`CF_IDO`（128）、`QEmacsState.ido_mode/ido_flex`。
* `qe.c`：`IDO_MAX_*` 宏；`ido_flex_match()`；`ido_match_rank()`；
  `ido_active()`；`complete_test()` 的 CF_IDO 分支（仅在 `cp->ido` 时生效）；
  `MinibufState` 新字段；`minibuffer_save_input()`（返回 0 表示分配失败，
  不会进入预览）、`minibuffer_restore_input()`、`minibuffer_ido_filter()`、
  `minibuffer_get_entry()`、`minibuffer_select()`、`minibuffer_open_popup()`；
  `do_minibuffer_complete()` 的 ido 分支与 cap/caption；`file_complete()` 的
  flex 路径。
* `variables.c`：`ido-mode`、`ido-flex`。
* `util.h`：`qe_shell_match()` 的声明参数名改为与 `util.c` 定义一致
  （只改参数名，顺序/类型不变；原本声明写反了）。

## 测试

`bash tests/ido/run.sh`（或 `make test-ido`）在真实 PTY 里跑 20 个用例，
每个用例自带临时 HOME 与 fixture 目录，可重复运行：

| 用例 | 覆盖点 |
| --- | --- |
| t01 | 弹窗 cap 200 + caption "(200 of N)" |
| t02 | 输入即过滤，不插 LCP，minibuffer 保留输入 |
| t03 | 唯一匹配自动补全并关窗 |
| t04 | 零匹配保留输入、不报错 |
| t05 | TAB 旧语义（LCP + 重复 TAB 关窗） |
| t06 | C-n/C-p 内联预览 + RET 提交 |
| t07 | C-p 空输入取历史 vs 有候选时选择 |
| t08 | find-file 新文件名不被弹窗劫持；逐字输入不被唯一匹配补全弄坏 |
| t09 | 非 CF_IDO 源（style-name）行为不变（含 caption 不带计数） |
| t10 | `ido-mode = 0` 打字不弹窗、TAB 仍插 LCP |
| t11 | flex 子序列匹配（开/关对比） |
| t12 | flex 打字路径不递归子目录；TAB-TAB 的旧递归仍可命中 |
| t13 | `ido-mode = 0` 时仍是大小写敏感 + glob 匹配（`find-W` 无匹配 / `*window*` 有匹配），开启时 `find-W` 大小写不敏感匹配 |
| t14 | 预览态下 DEL/C-d：先还原输入、按原语义删除、再重新过滤 |
| t15 | 预览态下 C-g：弹窗关闭、提示 Canceled.、回到原缓冲区 |
| t16 | `mode` 源：输入即过滤、唯一匹配补全 |
| t17 | `dir` 源：输入即过滤、只列目录、C-n 预览 + RET 生效 |
| t18 | `write-file`：有多个候选且未显式选择时，RET 仍写用户输入的名字 |
| t19 | `C-s` / `C-r` 打开列表、双向回绕、`RET` 提交选择 |
| t20 | `C-o` 手动列出候选，包括空输入及唯一匹配，不插入补全 |

PTY 与 VT100 屏幕模型复用 `tests/s7/test_pty.py`。
