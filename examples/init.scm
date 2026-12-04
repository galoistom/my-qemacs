;;; -*- mode: scheme -*-
;;;
;;; ~/.qe/init.scm -- QEmacs 基础配置（s7 Scheme）
;;;
;;; 这份文件对照 simple.el 写的，只保留 QEmacs 真正支持的设置，
;;; 目的是让你快速理解 QEmacs 的配置方式：
;;;
;;;   * 配置就是 Scheme 代码，启动时在 `qe-core.scm` 之后自动加载
;;;     （见 s7-auto-load-core，默认开启），不需要 qescript 包装；
;;;   * `set-var!` / `get-var`        == Emacs 的 setq / setq-default
;;;   * `set-style!` / `define-color!`== set-face-attribute / 主题
;;;   * `global-set-key` / `local-set-key` == global-set-key
;;;   * `add-hook!` / `when-mode`     == add-hook + xxx-mode-hook
;;;   * `define-command`              == defun + (interactive)
;;;   * 所有 `qe-*` 原语都可以直接调用（见 S7_SCHEME.md 的 API 表）
;;;
;;; 加载：把它放到 ~/.qe/init.scm 即可；`qe -q` 启动时不会加载任何配置。

;;; ===========================================================================
;;; 1. 默认变量（对应 simple.el 的 setq-default 部分）
;;; ===========================================================================
;;; 注意 QEmacs 有两层变量：
;;;   - `default-tab-width` / `default-fill-column` 是"全局默认值"，
;;;     新建 buffer 时用来初始化 buffer 级的 tab-width / fill-column；
;;;   - `tab-width` / `fill-column` 是 buffer 级变量（每个 buffer 独立），
;;;     所以在 init.scm 顶层直接 set 只会影响 *scratch*，
;;;     想按模式设置请用下面第 4 节的 when-mode。

(set-var! 'default-tab-width 4)       ; (setq-default tab-width 4)
(set-var! 'default-fill-column 80)    ; (setq-default fill-column 80)

;;; qegui 专用：白色光标拖尾，设为 0 即关闭。可选字体设置接受字体文件路径。
(when (qe-get-var "gui-cursor-trail")
  ;; (qe-set-var "gui-font-file" "~/.local/share/fonts/CascadiaMono.ttf")
  ;; (qe-set-var "gui-italic-font-file" "~/.local/share/fonts/CascadiaMonoItalic.ttf")
  ;; (qe-set-var "gui-icon-font-file" "~/.local/share/fonts/SymbolsNerdFontMono-Regular.ttf")
  (qe-set-var "gui-cursor-trail" 1200)
  (qe-set-var "gui-cursor-trail-threshold" 2)
  (qe-set-var "gui-cursor-opacity" 255))

;;; electric-pair-mode：输入 ( 自动补 ) —— QEmacs 的 auto-pair
(set-var! 'auto-pair 1)

;;; 行号：simple.el 用 global-display-line-numbers-mode，
;;; QEmacs 对应左上 gutter 的行号开关
(qe-cmd "global-linum-mode" 1)
;;; 只想显示在 mode line 上（不占 gutter）就用：
;;; (set-var! 'line-number-mode 1)

;;; 选中区域高亮（对应 Emacs 的 transient-mark-mode 视觉效果）
(set-var! 'hilite-region 1)

;;; 不生成 ~ 备份文件
(set-var! 'backup-inhibited 1)

;;; 搜索默认忽略大小写
(set-var! 'ignore-case 1)

;;; simple.el 里 menu-bar / tool-bar / scroll-bar / fringe 这些开关
;;; 在 TTY 版 qe 中本来就不存在（没有图形界面），无需也无从配置。

;;; ===========================================================================
;;; 2. 配色（对应 simple.el 的 load-theme 'wombat + set-face-attribute）
;;; ===========================================================================
;;; QEmacs 的 "face" 叫 style，属性名与 CSS 一致：
;;;   color / background-color / font-family / font-style / font-weight / font-size
;;; TTY 下颜色是 24-bit 转义序列，需要终端支持（kitty/alacritty/wezterm 都支持）。
;;; 24-bit 不可用时 QEmacs 会自动降级到最近的终端色。
;;;
;;; Emacs face            ->  QEmacs style
;;;   default             ->  default
;;;   region              ->  selection / region-hilite
;;;   mode-line           ->  mode-line
;;;   mode-line-inactive  ->  mode-line-inactive
;;;   font-lock-comment   ->  comment
;;;   font-lock-keyword   ->  keyword
;;;   font-lock-string    ->  string
;;;   font-lock-function  ->  function
;;;   font-lock-type      ->  type
;;;   font-lock-constant  ->  number

(set-style! 'default "color" "#f8f8f2")
(set-style! 'default "background-color" "#282a36")

(set-style! 'mode-line "background-color" "#44475a")
(set-style! 'mode-line "color" "#f8f8f2")
(set-style! 'mode-line-inactive "background-color" "#282a36")
(set-style! 'mode-line-inactive "color" "#6272a4")

(set-style! 'selection "background-color" "#44475a")
(set-style! 'region-hilite "background-color" "#44475a")
(set-style! 'highlight "background-color" "#44475a")

(set-style! 'comment "color" "#6272a4")
(set-style! 'keyword "color" "#ff79c6")
(set-style! 'string "color" "#f1fa8c")
(set-style! 'function "color" "#50fa7b")
(set-style! 'type "color" "#8be9fd")
(set-style! 'number "color" "#bd93f9")
(set-style! 'variable "color" "#8be9fd")
(set-style! 'preprocess "color" "#6272a4")
(set-style! 'tag "color" "#ff79c6")
(set-style! 'error "color" "#ff5555")

;;; isearch 高亮：Emacs 的 isearch / lazy-highlight
(set-style! 'search-hilite "background-color" "#ff79c6")
(set-style! 'search-hilite "color" "#282a36")
(set-style! 'search-match "background-color" "#6272a4")
(set-style! 'search-match "color" "#f8f8f2")

;;; 自定义颜色名可以在别处复用（也可直接写 "#rrggbb"）
(define-color! 'dracula-bg "#282a36")

;;; ===========================================================================
;;; 3. 键位（对应 simple.el 的 my/w-prefix + global-set-key 部分）
;;; ===========================================================================
;;; `qe-bind` 在按键或命令名写错时会直接抛错（qescript 时代的
;;; global-set-key 会静默失败），所以配置写错立刻能在 *errors* 里看到。
;;; QEmacs 默认已经绑定了 C-c w d 和 C-c w f，这里补齐同一棵前缀树。

;;; --- 窗口（simple.el 的 C-c w 前缀树）-----------------------------------
(global-set-key "C-c w t" "split-window-below")     ; split-window-below
(global-set-key "C-c w v" "split-window-right")     ; split-window-right
(global-set-key "C-c w d" "kill-buffer-and-window") ; 默认已有
(global-set-key "C-c w x" "delete-window")          ; delete-window
(global-set-key "C-c w f" "delete-other-windows")   ; 默认已有
(global-set-key "C-c w o" "other-window")           ; other-window
;; QEmacs 没有 balance-windows；maximize/minimize 用放大/缩小代替
(global-set-key "C-c w +" "enlarge-window")
(global-set-key "C-c w -" "shrink-window")

;;; --- 编辑 ---------------------------------------------------------------
;; C-. 绑到本文件第 6 节定义的自定义命令，绑定写在那里（命令必须先定义）
(global-set-key "C-c i" "indent-region")
(global-set-key "C-c D" "kill-whole-line")
(global-set-key "C-c E" "query-replace")
(global-set-key "C-c C-d" "backward-kill-word")
(global-set-key "C-c d" "kill-word")
(global-set-key "M-e" "mark-word")

;;; --- 文件 / 进程 / 帮助 --------------------------------------------------
(global-set-key "C-x c" "compile")
(global-set-key "M-\"" "shell-command")             ; 对应 M-" shell-command
(global-set-key "C-c e" "shell")                    ; 对应 eshell
(global-set-key "C-x C-q" "exit-qemacs")            ; 对应 kill-emacs
(global-set-key "C-h b" "describe-bindings")        ; 查看当前键位表

;;; 说明：simple.el 里用 Super 键的绑定（s-s / s-d / s-f）在终端里没有
;;; 对应键；M-+ / M-_ 的 text-scale 在 TTY 下也没有字号概念，故省略。

;;; ===========================================================================
;;; 4. 按模式配置（对应 simple.el 的 add-hook 'c-mode-hook 等）
;;; ===========================================================================
;;; 钩子是全局的（before-save / after-save / after-mode-change /
;;; after-load-file），所以判断放在回调里做 —— when-mode 已经帮你包好了。

;;; 所有模式：用空格缩进（indent-tabs-mode 是 window 级变量）
(add-hook! 'after-mode-change (lambda () (set-var! 'indent-tabs-mode 0)))

;;; C / C++：8 列 tab（tab-width 是 buffer 级变量，只影响当前 buffer）
(when-mode "C" (set-var! 'tab-width 8))
(when-mode "C++" (set-var! 'tab-width 8))

;;; Scheme / Lisp：2 列，并打开自动缩进（auto-indent 是 mode 级变量）
(when-mode "Scheme" (set-var! 'tab-width 2) (set-var! 'auto-indent 1))
(when-mode "ELisp" (set-var! 'tab-width 2) (set-var! 'auto-indent 1))

;;; ===========================================================================
;;; 5. 保存前自动清理行尾空白（对应 add-hook 'before-save-hook）
;;; ===========================================================================
(define (trim-trailing-whitespace)
  "删除每行末尾的空格和 TAB（挂在 before-save 上，保存前自动执行）。"
  (save-excursion
    (let ((last (line-number (point-max))))
      (let loop ((n last))
        (if (> n 0)
            (let* ((start (bol (goto-line n)))
                   (end (eol start)))
              ;; 从行尾往前删，避免删除后偏移失效
              (let back ((p end))
                (if (> p start)
                    (let ((ch (char-after (- p 1))))
                      (if (or (= ch 32) (= ch 9))
                          (begin (delete-region (- p 1) p)
                                 (back (- p 1)))))))
              (loop (- n 1))))))))

(add-hook! 'before-save trim-trailing-whitespace)

;;; ===========================================================================
;;; 6. 自定义命令（对应 simple.el 的 defun + global-set-key）
;;; ===========================================================================
;;; define-command 同时做两件事：定义同名的 Scheme 过程 + 注册成 QEmacs
;;; 原生命令（出现在 M-x 补全里、可绑键、可当钩子用）。
;;; 带交互参数时写 #:spec，例如 1 个 int 参数用 "p"（见 S7_SCHEME.md）。

(define-command (duplicate-line)
  "复制当前行到下一行（对应 simple.el 的 C-. duplicate-line）。"
  (let* ((start (bol (point)))
         (end (eol (point)))
         (text (buffer-string start end)))
    (goto-char end)
    (insert "\n" text)))

;;; 命令定义之后才能绑键（qe-bind 会检查命令是否存在）
(global-set-key "C-." "duplicate-line")

;;; ---------------------------------------------------------------------------
;;; 7. simple.el 里 QEmacs 没有对应物的部分（了解边界，避免白费力气）
;;; ---------------------------------------------------------------------------
;;;   which-key / ido / fido / dabbrev / completion-preview child frame
;;;        -- 没有可编程补全框架；M-x 补全、filename 补全、buffer 补全内建。
;;;   gc-cons-threshold / read-process-output-max
;;;        -- C 实现，没有 Lisp GC 可调。
;;;   auto-save-default / auto-save-timeout / auto-save-interval
;;;        -- 没有自动保存，只有 backup-inhibited（.BAK 文件）。
;;;   set-face-attribute 的全部属性（:box :underline :slant ...）
;;;        -- 只有 color/background-color/font-family/font-style/font-weight/font-size，
;;;           TTY 下字号字体也无效。
;;;   text-scale-increase/decrease、Super 键、child frame
;;;        -- TTY 没有字号，也没有独立窗口系统；scope 明确不含 X11。
;;;   balance-windows / duplicate-line / move-line-up/down
;;;        -- 内建命令不存在，duplicate-line 这里手写了一个示例。
;;;   eshell / org / dired-extra / wdired / rgrep / zap-to-char
;;;        -- 没有对应实现；shell 缓冲用 M-x shell，目录用 M-x dired。
;;;   battery / mode-line 自定义
;;;        -- mode line 格式不可编程（部分可用 set-style 改配色）。
