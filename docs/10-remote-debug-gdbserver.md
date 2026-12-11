# V3s 远程调试：gdbserver + VS Code 操作与知识

2026-12-11 在 V3s 板上把远程调试全链路跑通：板上跑静态 gdbserver，Ubuntu 虚拟机里 VS Code 打断点、看变量、看调用堆栈。本文档把当天的操作步骤和涉及的知识系统列清，供以后查。结论先行、数值皆实测；凡写“实测”指 2026-12-11 当天在板上/虚拟机里验证过，凡写“待验”指只在宿主机验过、板上还没跑。

一句话版流程：交叉编译带 `-g` 的程序 → 一份拷板上、一份留客户端 → 板上 `gdbserver :1234 <程序>` → VS Code 配好 `launch.json` 按 F5 → 断点停住看变量。改完代码重复时，先停调试会话再覆盖文件（§5.3）。

## 0. 实测环境对照

| 项 | 值（2026-12-11 实测） |
|---|---|
| 板子 | Lichee Pi Zero（V3s，ARM 32 位硬浮点 armhf），内核 5.2.0，glibc 2.25，64MB 内存，IP `192.168.1.101` |
| 客户端 | Ubuntu 虚拟机（用户 `ubt`，IP `192.168.1.100`），VS Code + C/C++ 扩展 + `gdb-multiarch` |
| 板上 gdbserver | GDB 8.3 源码静态交叉编译，1,047,704 字节，sha256 `6c6b38bb2d2b40c34af60439b920902125f8dc26a44981e704f5b5385a0262eb`；交付包 `v3s_gdbserver_static.zip` 500,905 字节，sha256 `73688f9d446f3c1a9b7f8181ba86e2a9afbcbe68ffbc2097b303377fea3c068f` |
| 板上验证 | `gdbserver --version` 打印 `GNU gdbserver (GDB) 8.3`，`configured as "arm-linux-gnueabihf"` |
| 测试程序 | `hell.c` + `sum.c`/`sum.h` 多文件示例（§3.3），板上路径 `/usr/create_by_E/code_debug/hell` |
| 跑通证据 | 板上终端打印 `Remote debugging from host 192.168.1.100, port 9709`；VS Code 断点停在 `compute_sum`，Locals 显示 `n=100`、`sum=0`，调用堆栈 `compute_sum (hell.c:7)` ← `main (hell.c:16)` |

## 1. 原理：客户端 / gdbserver 分工

### 1.1 谁干什么

远程调试把调试器拆成两半，中间用 GDB 远程串行协议（Remote Serial Protocol）通信，本例走 TCP：

- **板上 gdbserver**：小而专。它负责启动（或 attach）被调试程序，用 `ptrace` 控制它——停在断点、单步、读寄存器和内存——再把结果通过协议回给客户端。它**不需要符号表、不需要源码**，甚至不知道函数叫什么名字，只认地址。
- **客户端 gdb**（虚拟机里的 `gdb-multiarch`，由 VS Code 驱动）：负责一切“聪明”的事——读带符号的程序副本，把地址翻译成源码行和变量名，维护断点表，显示变量和堆栈。

所以符号文件放在客户端一侧，板上那份程序可以 stripped（剥掉符号，体积小）；但两份必须是**同一次构建**的产物，否则地址对不上，断点会停错行、变量值全是垃圾。§3.4 展开。

```mermaid
sequenceDiagram
    participant VS as VS Code（虚拟机）
    participant GDB as gdb-multiarch（虚拟机）
    participant GS as gdbserver（板上）
    participant P as 被调试程序（板上）
    GS->>P: fork + ptrace 启动，停在入口
    GS-->>GS: Listening on port 1234
    VS->>GDB: F5，读 launch.json
    GDB->>GS: TCP 连接 192.168.1.101:1234
    GS-->>GS: Remote debugging from host 192.168.1.100
    GDB->>GS: 下断点（地址）、continue
    P-->>GS: 命中断点，ptrace 停住
    GS-->>GDB: 停住事件 + 寄存器
    GDB-->>VS: 用本地符号翻译成源码行/变量，显示
```

### 1.2 交叉调试与 gdb-multiarch

客户端是 x86_64，目标是 ARM，这叫**交叉调试**。普通 `gdb` 只认本机架构，读不了 ARM 的 ELF 和寄存器；`gdb-multiarch` 是编译时打开了多架构支持的 gdb，能读 ARM 程序、按 ARM 寄存器布局解析协议回包。Ubuntu 里 `sudo apt install gdb-multiarch` 即可。也可以用交叉工具链自带的 `arm-linux-gnueabihf-gdb`（Windows 上则是 Arm GNU Toolchain 的 `arm-linux-gnueabihf-gdb.exe`），效果等价；本例用 gdb-multiarch，因为虚拟机里一条 apt 命令就装好。

判断“是不是真在远程调”的三个证据（当天都核过）：

1. 被调试程序是 ARM 二进制，x86 虚拟机本地根本执行不了，能跑就只可能在板上；
2. 板上 gdbserver 终端打印 `Remote debugging from host <虚拟机IP>`，程序的 `printf` 输出也打在板上终端，不在 VS Code 里（原因见 §5.4）；
3. VS Code 的 Registers 面板展开是 `r0`、`r1`、`sp`、`pc` 等 ARM 寄存器名，不是 x86 的 `rax`。

## 2. 板上 gdbserver 部署

### 2.1 为什么工具链自带的那份用不了

ARM GNU 工具链的 sysroot 里其实带了一份 gdbserver（`arm-linux-gnueabihf/libc/usr/bin/gdbserver`），但它是**动态链接**的：依赖 `libdl`、`libstdc++`、`libm`、`libgcc_s`、`libc`，且符号版本要求到 **GLIBC_2.28**。板上 glibc 是 **2.25**，加载器直接拒绝，跑不起来。这是嵌入式板子的常态：工具链 sysroot 的 glibc 版本通常比板上 rootfs 新，动态链接的工具拷过去十有八九缺符号。

解法和本项目其他板上工具（Dropbear、sftp-server、alsa-utils）一样：**静态编译**。静态二进制把 libc 等库全打进自己体内，不依赖板上任何库，只认 CPU 架构和内核系统调用接口。

### 2.2 静态交叉编译 gdbserver

用与工具链同代的 GDB 8.3 源码，只编 gdbserver 子目录（8.3 的顶层没有 `all-gdbserver` 目标，gdbserver 在 `gdb/gdbserver` 下可独立 configure）：

```bash
wget https://ftp.gnu.org/gnu/gdb/gdb-8.3.tar.xz
tar xf gdb-8.3.tar.xz
mkdir build && cd build
../gdb-8.3/gdb/gdbserver/configure \
  --host=arm-linux-gnueabihf \
  CC=arm-linux-gnueabihf-gcc \
  CXX=arm-linux-gnueabihf-g++ \
  LDFLAGS=-static \
  --disable-inprocess-agent
make -j$(nproc)
arm-linux-gnueabihf-strip gdbserver
```

逐项说明：

- `--host=arm-linux-gnueabihf`：告诉 configure 产物跑在 ARM Linux 硬浮点上，这是交叉编译的开关；`CC/CXX` 指向交叉编译器（须在 PATH 里）。
- `LDFLAGS=-static`：关键一步，编出不挑板上 glibc 的静态版。代价是 `dlopen` 不可用——gdbserver 运行时辅助加载 `libthread_db` 会失败，表现为线程名等信息可能缺失，但断点、单步、变量、堆栈都正常（实测如此）。
- `--disable-inprocess-agent`：关掉进程内跟踪代理（IPA），静态链接下用不上，关掉少一类构建问题。
- 工具链选择有讲究：本板内核 5.2.0 不支持 `clone3` 系统调用，新工具链静态 glibc 的 `pthread_create` 会走 `clone3` 并崩溃（见 07 §1.6）。所以用 ARM GNU 8.3 老工具链编，编完核对二进制里 `__clone3` 符号为 0、无 `DT_NEEDED`、无 GLIBC 版本引用，三项全过才交付。

### 2.3 换一块板子要不要重编

- **还是 ARM 32 位硬浮点**（armhf，如全志 H3、i.MX6 一类）：这份静态版直接拷过去就能用，不用重编。静态版不依赖板上 glibc，只认架构和内核。
- **换架构**（ARM64、RISC-V、MIPS）：按新架构重编，改 `--host` 三元组和编译器前缀即可，命令骨架不变。
- **Buildroot 的 rootfs**：先在板上 `which gdbserver` 看看，很多镜像已经带了；没带的话在 Buildroot menuconfig 里勾上 gdb 包的 gdbserver 选项、重编 rootfs 就有，不用手动编。手动编的价值在于不用动 rootfs、拷一个文件就完事。

GDB 版本与客户端不必严格一致，远程协议跨版本一般兼容；接近最好，本例板上 8.3、客户端 gdb-multiarch（Ubuntu 仓库版）实测无碍。

### 2.4 安装与验证

```bash
# 板上（串口或 ssh 终端）
chmod +x /usr/bin/gdbserver
gdbserver --version
# GNU gdbserver (GDB) 8.3
# ...
# This gdbserver was configured as "arm-linux-gnueabihf"
```

打印出版本号和配置三元组，即部署完成。文件传输方式见 §6。

## 3. 被调试程序准备

### 3.1 编译选项：`-g -O0`

```bash
arm-linux-gnueabihf-gcc -std=gnu99 -O0 -g -o hell hell.c sum.c
```

- `-g`：把 DWARF 调试信息（源码行号、变量名与位置、类型）写进 ELF。没有它，客户端只有地址，断点只能打汇编、变量看不了。符号留在客户端那份副本里即可，板上那份可以再 `strip` 瘦身。
- `-O0`：关优化。优化会内联函数、重排指令、把变量放进寄存器甚至优化掉，单步会跳来跳去、变量显示 `<optimized out>`。调试构建用 `-O0`，发布构建再开优化，两份分开。
- `-std=gnu99`：当天实测的坑。虚拟机里这个 gcc 默认是老标准，不允许在 `for` 里声明变量，`for (int i = 1; ...)` 直接报错 `'for' loop initial declarations are only allowed in C99 or C11 mode`。加上 `-std=gnu99`（或 gnu11）即过。老工具链默认标准偏旧，写现代 C 写法时记得显式指定。

### 3.2 `-o` 参数顺序：写反会覆盖源文件

当天实测：`gcc -O0 -g -o hell.c hell` 把输出文件名写成了 `hell.c`、输入文件写成不存在的 `hell`，报错“没有输入文件”——**幸好报错了**，若输入文件恰好存在，`-o hell.c` 会把源文件覆盖成二进制。记住：`-o` 后面跟的是**输出**文件名，源文件是位置参数。正确写法见 §3.1。

### 3.3 多文件示例

单文件和多文件调试方式完全一样，区别只在编译时把所有 `.c` 一起编、每个都带 `-g`。当天用的示例（`compute_sum` 单独一个文件）：

```c
/* sum.h */
#ifndef SUM_H
#define SUM_H
int compute_sum(int n);
#endif
```

```c
/* sum.c */
#include "sum.h"
int compute_sum(int n)
{
    int sum = 0;
    for (int i = 1; i <= n; i++)
        sum += i;
    return sum;
}
```

```c
/* hell.c */
#include <stdio.h>
#include <unistd.h>
#include "sum.h"

int main(void)
{
    int round = 0;
    while (1) {
        int s = compute_sum(100);
        printf("round %d: sum=%d\n", round, s);
        fflush(stdout);
        round++;
        sleep(2);
    }
    return 0;
}
```

要点：

- 跨文件的函数**不能写 `static`**（`static` 是文件内可见，链接时找不到），声明放头文件。
- 死循环 + `sleep` 是故意留的：程序一直活着，attach 模式（§5.2）也能验；`fflush(stdout)` 保证输出及时出现在板上终端（stdout 重定向到非终端时默认全缓冲，不刷会攒着不显示）。
- 断点打在 `sum.c` 里、F11 步入自动跳文件，VS Code 按 DWARF 里的路径找源码。
- 文件多了用 Makefile 管编译（自动收集 `.c`、统一 `-g`），调试配置不用改。§7.2 的一键模板就是这么做的。

### 3.4 符号副本与源码路径对齐

三条规则，违反任何一条断点都会出问题：

1. **同一次构建**：客户端 `program` 指向的那份带符号二进制，必须和板上跑的那份是同一次编译的产物（板上那份可以是它的 stripped 版）。重新编译后两边都要换新，忘了换客户端那份，行号和变量全错位。
2. **编译目录 = 工作区目录**：DWARF 里记的是编译时的源码路径。VS Code 打开的文件夹与编译时所在目录一致，断点才能对上；不一致时断点变灰（未验证），解法是在 `launch.json` 里加 `sourceFileMap` 把编译路径映射到本地路径。
3. **目录不必与板上相同**：`launch.json` 里的 `program`、`cwd` 都是客户端本地路径；板上路径只在启动 gdbserver 的命令里出现。两边靠符号里的地址对应，不要求目录一致（当天板上在 `/usr/create_by_E/code_debug/hell`，虚拟机工作区是另一个目录，照常调）。


## 4. VS Code 配置

### 4.1 前提

- 虚拟机装 C/C++ 扩展（ms-vscode.cpptools，提供 `cppdbg` 调试类型）；
- 虚拟机装 `gdb-multiarch`（`sudo apt install gdb-multiarch`）；
- 工作区文件夹里有源码和带符号的程序副本（§3.4）；
- 板上 gdbserver 已启动并在 Listening（§5.1），或用 §7.2 模板的 preLaunchTask 自动启动。

### 4.2 launch.json 逐字段讲解

`.vscode/launch.json` 默认不存在，要自己建（资源管理器新建文件夹 `.vscode`，里面新建 `launch.json`）。当天实测可用的全文：

```json
{
    "version": "0.2.0",
    "configurations": [
        {
            "name": "V3s 远程调试",
            "type": "cppdbg",
            "request": "launch",
            "program": "${workspaceFolder}/hell",
            "args": [],
            "stopAtEntry": false,
            "cwd": "${workspaceFolder}",
            "externalConsole": false,
            "MIMode": "gdb",
            "miDebuggerPath": "/usr/bin/gdb-multiarch",
            "miDebuggerServerAddress": "192.168.1.101:1234"
        }
    ]
}
```

| 字段 | 含义 | 注意 |
|---|---|---|
| `name` | 配置名，显示在运行和调试面板 | 随便起 |
| `type` | `cppdbg`，C/C++ 扩展提供的调试器类型 | 没装扩展 F5 直接报错 |
| `request` | `launch` 表示由调试器启动程序（经 gdbserver 在板上启动） | attach 已运行进程是另一种模式，见 §5.2 |
| `program` | **客户端本地**带符号的程序副本路径，gdb 从它读符号 | 不是板上路径；必须与板上那份同一次构建（§3.4） |
| `args` | 传给被调试程序的命令行参数 | 本例无 |
| `stopAtEntry` | 是否在入口（main）先停一下 | `false` 直接跑到第一个断点 |
| `cwd` | 客户端 gdb 的工作目录 | 影响源码相对路径解析，与工作区一致最省事 |
| `externalConsole` | 是否另开外部控制台 | 远程调试下程序输出在板上终端（§5.4），这里设 `false` |
| `MIMode` | 底层调试器协议模式，`gdb` | MI 是 gdb 的机器接口，VS Code 靠它和 gdb 对话 |
| `miDebuggerPath` | **客户端** gdb 的路径（虚拟机里的 `/usr/bin/gdb-multiarch`） | 不是板子端的；板子端只有 gdbserver |
| `miDebuggerServerAddress` | 板上 gdbserver 的 `IP:端口` | IP 是板子的（STA 模式路由器分配的地址，或 AP 模式 `192.168.10.1`）；端口见下 |

端口 `1234` **不是固定的**，只是惯例：启动 gdbserver 时写多少，`miDebuggerServerAddress` 就填多少，两端一致即可。端口被占用时 gdbserver 启动失败，换一个（如 2345）两边一起改。

### 4.3 操作

1. 打开源码，在行号左边点击打断点（红点）。当天断点打在 `hell.c` 调用 `compute_sum(100)` 那行和函数内部；
2. 确认板上 gdbserver 在 Listening；
3. 按 **F5** 启动。程序在板上运行，停在断点处，左侧出现变量面板（Locals）、监视、调用堆栈；
4. **F10** 单步越过、**F11** 步入函数、**F5** 继续；鼠标悬停在变量上也能看值；
5. 展开 Registers 面板看 ARM 寄存器名，验证确实在远程调（§1.2）。

一个当天遇到的正常现象：断点停在 `for (int i = 1; ...)` 那行时，Locals 里 `i` 显示一个很大的负数（如 `-1225315496`），`sum=0`、`n=100`。这是因为停住时 `for` 的初始化还没执行，`i` 是未初始化的栈上垃圾值，不是调试错位。F10 单步两下 `i` 变 1、`sum` 开始累加，即完整验证。

不用 VS Code 也能调，命令行等价流程：

```bash
# 虚拟机
gdb-multiarch hell
(gdb) target remote 192.168.1.101:1234
(gdb) break compute_sum
(gdb) continue
(gdb) print n
(gdb) next
(gdb) print sum
```

## 5. 会话生命周期

### 5.1 启动与一次会话

板上（ssh 或串口终端）：

```bash
gdbserver :1234 /usr/create_by_E/code_debug/hell
# Process /usr/create_by_E/code_debug/hell created; pid = 5693
# Listening on port 1234
```

停在 Listening 等客户端连，这个终端不要关。客户端连上后打印 `Remote debugging from host 192.168.1.100, port 9709`（后一个端口是客户端的临时端口，每次不同）。

**gdbserver 默认一次会话后退出**：VS Code 点红色停止按钮结束会话，板上被调试进程被杀，gdbserver 随之退出。下次调试要在板上重新启动它。想常驻加 `--multi`：

```bash
gdbserver --multi :1234
```

`--multi` 模式下 gdbserver 不预先启动程序，客户端连上后用 `target remote` + `file`/`run`（或 extended-remote）控制，可连续多次会话。但覆盖程序文件前照样要先停掉正在跑的那个进程（§5.3）。

### 5.2 attach 模式

调试已经在跑的进程（比如时钟 UI 本体、nespad 守护进程）：

```bash
gdbserver --attach :1234 $(pidof hell)
```

客户端配置相同。attach 后进程被 ptrace 接管并停住，断开时进程继续运行（gdb 里 `detach`）或被杀，取决于客户端结束方式。§3.3 的示例程序带死循环，就是为了 attach 也能验。

### 5.3 重传文件前先停调试：text file busy

改完代码重新编译、往板上覆盖程序时，顺序必须是：

1. VS Code 点红色停止按钮，结束会话（板上进程被杀，gdbserver 自动退出）；
2. 传新文件覆盖（FileZilla/scp，§6）；
3. 板上重新启动 gdbserver；
4. VS Code F5。

原理：Linux 不允许写入正在执行的程序文件，`open(O_TRUNC)` 会得到 `ETXTBSY`（text file busy）。没停调试就传，FileZilla 报传输失败就是这个原因。绕法是上传到新文件名再 `mv` 覆盖（rename 换目录项，旧 inode 继续跑），但运行中的仍是旧代码，要用新代码终究得重启进程，所以正道还是先停会话。§7.2 的模板把“杀旧进程”做进了 preLaunchTask，免手动。

### 5.4 printf 去向由启动终端决定

代码里没有指定串口。`printf` 写的是进程的 stdout，**继承自启动它的那个终端**：

- 从 ssh 终端启动 gdbserver → 被调试程序的输出打在 ssh 终端；
- 从串口终端登录启动 → 输出打在串口；
- 想强制指定：重定向 `./hell > /dev/ttyS0 2>&1`，或代码里自己 `fopen("/dev/ttyS0", "w")` 写。

所以“插上串口就能看到 printf”是误解——串口终端能看到板子的登录提示和内核日志，但程序输出不会自己跑到串口，除非从串口启动它。当天 `round 0: sum=5050` 打在板上 ssh 终端，正是这条规则的证据。

### 5.5 串口作调试通道（无网络时）

gdbserver 也能走串口，这是另一种传输方式，不是“串口打断点”的特殊功能：

```bash
# 板上
gdbserver /dev/ttyS0 /usr/bin/hell
# 客户端
(gdb) target remote /dev/ttyUSB0
```

没网络时才用；波特率低、传符号相关数据慢。有网线/WiFi 时 TCP 是正道，本例全程走 TCP，不需要串口参与调试。

## 6. 文件传输与编辑

### 6.1 ssh / scp / sftp

Ubuntu 自带 OpenSSH 客户端，不用装。板上跑 Dropbear（SSH 服务端）+ 静态 sftp-server，所以三条都通（实测）：

```bash
ssh root@192.168.1.101
scp hell root@192.168.1.101:/usr/create_by_E/code_debug/
sftp root@192.168.1.101
```

虚拟机 NAT 还是桥接都能连，这是出站连接，不受影响。

### 6.2 FileZilla 与 UTF-8 设置

图形化拖拽传文件用 FileZilla（`sudo apt install filezilla`），协议 SFTP、端口 22。当天踩的坑：连上后报“收到无效字节，将禁用 UTF-8 编码。请在站点管理器中强制选择 UTF-8 编码”，中文文件名显示异常。设置位置不在快速连接栏，必须走站点管理器：

1. 文件 → 站点管理器（Ctrl+S）；
2. 新站点：协议 SFTP，主机 `192.168.1.101`，端口 22，用户 root；
3. **高级**选项卡 → 服务器字符集 → **强制使用 UTF-8**；
4. 连接。以后从站点管理器连这个站点。

另一个当天实测的传输失败：远程路径写成了 `/usr/bin/free/hell`，板上没有 `/usr/bin/free` 这个目录，FileZilla 报“无法启动传输”。先在远程窗格进入目标目录再拖放，落点路径就不会错。传输失败先看失败队列里的“原因”列和目标路径，再怀疑别的。

### 6.3 sshfs 挂载

sshfs（SSH FileSystem）通过 SSH/SFTP 把远程目录挂载成本地目录，板上不用装任何东西（有 SSH/SFTP 即可）：

```bash
sudo apt install sshfs
mkdir -p "/home/ubt/桌面/fileZilla_path/v3s"
sshfs root@192.168.1.101:/usr/create_by_E "/home/ubt/桌面/fileZilla_path/v3s"
# 用完卸载
fusermount -u "/home/ubt/桌面/fileZilla_path/v3s"
```

`~` 是家目录（本例 `/home/ubt`），挂载点建在哪都行。挂上后 VS Code 打开挂载目录就是在原地编辑板上文件，保存即生效，省上传下载。和 FileZilla 的区别：FileZilla 是手动拷文件，sshfs 是挂成本地目录、任何程序都能直接用。

两个注意点（当天都碰到了）：

- **网络断了挂载点会卡住**，访问它的程序跟着 hang，`fusermount -u` 卸载重挂；
- **别在挂载目录里编译**：当天在 sshfs 挂载目录里交叉编译，文件 IO 全走网络，虚拟机卡死了一次。正确姿势是本地目录编译，产物再拷到板上（scp/FileZilla/拷进挂载目录都行）。

### 6.4 VS Code Remote-SSH 为什么连不上 V3s

当天实测：Ubuntu 终端 ssh 能连板子，VS Code Remote-SSH 连不上。不是配置问题，是板子跑不了 VS Code Server：Remote-SSH 要在远端安装一个 server 程序，要求 64 位（x64/arm64）和 glibc 2.28 以上；V3s 是 32 位 ARM、glibc 2.25、64MB 内存，三个条件都不满足。

替代方案都不需要在板上装东西：sshfs 挂载后本地编辑（§6.3）、VS Code SFTP 扩展保存自动上传、以及本文的 launch.json 直连 gdbserver——**远程调试不依赖 Remote-SSH**，`miDebuggerServerAddress` 指向板子即可。

## 7. 实测记录与一键模板

### 7.1 2026-12-11 跑通记录

当天顺序：静态 gdbserver 交付 → 拷板上 `--version` 验证 8.3 → 写多文件示例程序 → 编译踩 `-o` 写反（§3.2）、老标准 `for` 声明（§3.1）两个坑 → 虚拟机在 sshfs 挂载目录编译时卡死（§6.3），改本地编译 + FileZilla 传 → 传错目录失败一次（§6.2）→ 板上 `gdbserver :1234 /usr/create_by_E/code_debug/hell` Listening → 建 `.vscode/launch.json`（§4.2）→ F5 断点停住，`n=100`、`sum=0`、`i` 未初始化垃圾值（§4.3）→ 板上 `Remote debugging from host 192.168.1.100, port 9709` 确认。链路至此完整跑通：板上 gdbserver、虚拟机 VS Code 打断点看变量。

以后调时钟 UI 本体或 nespad，同样套路：编译加 `-g` 留一份符号版在虚拟机（板上可 stripped），attach 模式（§5.2）调已运行进程。

### 7.2 一键模板（preLaunchTask 自动化）

手动流程最烦的两步是重传前停 gdbserver（§5.3）和每次手动上传/启动。一键模板 `v3s_vscode_debug_template_v1.zip`（4,527 字节，sha256 `dc9a71ba8cc5e34b30bdf8b0f5ac1a14a0c0027c73abd05ab81224528f393a80`）把它们收进 F5：内含 `hell.c` + `sum.c` + `sum.h`、自动收集全部 `.c` 且都带 `-g` 的 Makefile、配好 `preLaunchTask` 的 `.vscode/launch.json` 与 `tasks.json`、deploy 脚本和 README。用法：虚拟机解压，VS Code 打开 `v3s_debug_template` 文件夹，`sum.c` 里打断点按 F5——自动编译、先杀板上旧 gdbserver/hell（免 text file busy）、上传到板上 `/usr/create_by_E/code_debug/hell`、后台启动 `gdbserver :1234`，然后 VS Code 自动连上。改完代码再按 F5 即可。

注意点：板子 IP 默认实测的 `192.168.1.101`，DHCP 换了要改 deploy 脚本和 `launch.json` 两处；ssh/scp 会在终端问 3 次 root 密码，模板 README 里有一行配免密的方法；程序 `printf` 输出在板上 `/tmp/gdbserver.log`。验证状态如实记：模板在宿主机验过两个 json 合法、脚本语法无误、源码编译运行输出 `round 0: sum=5050`；**板上 F5 全流程待验**。

## 8. 常见报错速查表

| 现象 | 原因 | 解法 |
|---|---|---|
| 工具链自带 gdbserver 拷板上跑不起来 | 动态链接要 GLIBC_2.28，板上 glibc 2.25 | 静态交叉编译（§2.2），或 Buildroot 勾选自带（§2.3） |
| `'for' loop initial declarations are only allowed in C99 or C11 mode` | 老 gcc 默认标准太旧 | 编译加 `-std=gnu99`（§3.1） |
| `gcc: 错误：hell：没有那个文件或目录` / 没有输入文件 | `-o` 后写了源文件名，参数反了 | `-o <输出> <源文件...>`（§3.2）；小心别覆盖源文件 |
| 断点灰色/未验证，停不住 | 编译目录与 VS Code 工作区不一致，或客户端符号副本不是同一次构建 | 对齐目录或加 `sourceFileMap`；两边换同一次构建产物（§3.4） |
| 变量显示 `<optimized out>`、单步乱跳 | 开了优化 | 调试构建用 `-O0 -g`（§3.1） |
| 停在 `for` 行 `i` 是大负数 | 初始化还没执行，未初始化垃圾值 | 正常，单步后即正常（§4.3） |
| F5 报错找不到调试器 | 没装 C/C++ 扩展或 gdb-multiarch | 装 ms-vscode.cpptools；`sudo apt install gdb-multiarch`（§4.1） |
| F5 连不上板子 | gdbserver 没启动/已退出，或 IP/端口两端不一致 | 板上先起 gdbserver 看到 Listening；核对 `miDebuggerServerAddress`（§4.2、§5.1） |
| gdbserver 启动失败，端口占用 | 1234 被上一个会话/进程占着 | 换端口，两端一起改（§4.2） |
| 覆盖程序传输失败（text file busy） | 程序还在运行，Linux 禁止写正在执行的程序 | 先停调试会话再传（§5.3） |
| printf 不出现在 VS Code/串口 | 输出继承启动终端，在板上 ssh 终端 | 去板上终端看；要改去向用重定向（§5.4） |
| FileZilla“收到无效字节，禁用 UTF-8” | 站点字符集没强制 UTF-8 | 站点管理器 → 高级 → 服务器字符集 → 强制使用 UTF-8（§6.2） |
| FileZilla“无法启动传输” | 远程目标目录不存在（如 `/usr/bin/free`） | 远程窗格先进入目标目录再拖放（§6.2） |
| 在挂载目录编译虚拟机卡死 | sshfs 文件 IO 走网络 | 本地编译，产物再拷板上（§6.3） |
| VS Code Remote-SSH 连不上，终端 ssh 正常 | 板子跑不了 VS Code Server（32 位 ARM、glibc 2.25、64MB） | sshfs/SFTP 扩展编辑；调试用 launch.json 直连 gdbserver（§6.4） |
| 线程名等信息缺失 | 静态 gdbserver `dlopen` 不可用，`libthread_db` 加载失败 | 不影响断点/单步/变量，接受即可（§2.2） |

## 附录：命令速查

```bash
# 编译（虚拟机，本地目录）
arm-linux-gnueabihf-gcc -std=gnu99 -O0 -g -o hell hell.c sum.c

# 传板上
scp hell root@192.168.1.101:/usr/create_by_E/code_debug/

# 板上启动（ssh/串口终端，保持不关）
gdbserver :1234 /usr/create_by_E/code_debug/hell
# 或 attach 已运行进程
gdbserver --attach :1234 $(pidof hell)

# 客户端命令行调试（或 VS Code F5）
gdb-multiarch hell
(gdb) target remote 192.168.1.101:1234
(gdb) break compute_sum
(gdb) continue
```

改代码循环：停会话（红方块）→ 重新编译 → 传板上 → 板上重启 gdbserver → F5。用 §7.2 模板则只按 F5。
