# 把 USB 打印机变成局域网打印机（大麦盒子 DM1016 实测）

大麦盒子 DM1016（Android 4.4.2，只有**一个** USB 口）插上佳能 MG2400 之后，盒子跑一个叫 `printd` 的守护进程，把网口收到的打印字节原样写进打印机的 USB 批量端点。电脑上添加一台 IP 打印机（端口 TCP 9100）就能打印，**电脑侧不装任何额外客户端**，只装打印机自己的官方驱动。

```
[ Windows / Mac / Linux ]
        │  TCP 9100 (raw / JetDirect)
        ▼
[ DM1016 盒子 ]  printd  ← 从 /dev/bus/usb/... 直接 bulk 写
        │  USB (usbfs, 不经过 Android 打印框架)
        ▼
[ 佳能 MG2400 ]
```

## 为什么必须这么绕

三条硬约束决定了方案：

1. **盒子内核没有 `usblp`**。`/proc/devices` 里没有，`/dev/usb/lp0` 不存在，`/system/lib/modules` 也是空的 —— 经典 Linux 打印服务器路线（往 `/dev/usb/lp0` 写）直接死掉。
2. **Android 没有 CUPS**。想在盒子上用共享打印机那种做法（跑 CUPS + 打印机 PPD）不成立。
3. **MG2400 是“主机型 / GDI 打印机”**。它不吃 PCL/PS，页面是由 Windows 上的厂商驱动先渲染成光栅数据再流给打印机的。所以**渲染只能留在电脑侧**，盒子唯一能做的就是“字节搬运工”。

结论：在盒子上只做一件事 —— 拿到打印机 USB 上的 bulk OUT 端点，把 TCP 流写进去。剩下的全交给电脑的佳能驱动。这也顺带解释了**为什么只能打印、不能扫描**：一体机的扫描走的是另一个接口，需要专门的传输协议。

## 原理细节

`printd` 用 `usbfs`（也就是 `/dev/bus/usb/BBB/DDD` 这个设备节点）直接操作 USB，完全不碰 Android 的 `UsbManager`，所以：

- 不会有“允许访问 USB 设备”的权限弹窗；
- 重启后不需要重新授权；
- 不需要 root 也**能打开设备节点**（`/dev/bus/usb/*/*` 权限是 `666`），但安装到 `/data/local` 和写开机钩子需要 root。

流程：扫描 `/sys/bus/usb/devices` → 找 `bInterfaceClass == 07`（Printer）的接口 → `USBDEVFS_CLAIMINTERFACE` → 从 sysfs 读端点地址 → `USBDEVFS_BULK` 循环发送 → 一份任务结束发 `USBDEVFS_BULK`(0 长度) + `USBDEVFS_CLEAR_HALT` 收尾。

两个实用的细节：

- 接口号必须从 sysfs 的 `bInterfaceNumber` 读，**不能**把 `3-1:1.1` 里的 `1` 当接口号（一体机常见 iface 0 = 厂商私有/扫描，iface 1 = Printer，写错了 `CLAIMINTERFACE` 直接 `ENOENT`）。
- 每次任务开始前重新扫一遍设备节点：USB 拔插后 `devnum` 会变，写死路径会在第二天早上失效。

MG2400 实测参数（想加别的机型照这个格式改）：

| 项 | 值 |
|---|---|
| VID:PID | `04a9:176c` |
| 节点 | `/dev/bus/usb/003/003`（bus 号随插口变） |
| 打印接口 | `3-1:1.1`，iface `1`，class 07 / sub 01 / proto 02 |
| 端点 | `ep_out=0x01`，`ep_in=0x82` |
| 另一接口 | `3-1:1.0`，class ff，端点 07/88/89（扫描/状态，本方案不用） |

## 前提

- 盒子已 root（能跑 `/system/xbin/subin -c '...'` 或 `su -c`），市面上的 DM1016 一键 root 工具即可。
- 盒子开了 ADB over TCP，电脑上 `adb connect 192.168.10.21:5555` 成功。
- 盒子联网（有线或 Wi-Fi 都行），电脑和盒子同网段。
- 打印机 USB 线插盒子上，通电开机（**盒子只有一个 USB 口，插了打印机就不能插 U 盘**）。

## 快速开始

```powershell
# 1) 安装到盒子（需要 root，默认从 /system/xbin/subin 提权，别的 ROM 用 -Root 改）
.\scripts\vm-install.ps1 -Device 192.168.10.21:5555 -Adb C:\platform-tools\adb.exe

# 2) 电脑侧：驱动 + 端口 + 打印机（管理员 PowerShell）
.\scripts\windows-setup.ps1 -Ip 192.168.10.21 -DriverInf "C:\Temp\mg2400\Driver\MG2400P6.inf" -Test
```

第二步的 `-DriverInf` 怎么来见下面“Windows 侧准备”。

## 手动安装（不想用脚本时）

```bash
adb connect 192.168.10.21:5555
adb push bin/printd /data/local/tmp/printd
adb push device/start.sh /data/local/tmp/printd-start.sh
adb shell "/system/xbin/subin -c 'mkdir -p /data/local/printd; cp -f /data/local/tmp/printd /data/local/printd/printd; cp -f /data/local/tmp/printd-start.sh /data/local/printd/start.sh; chmod 755 /data/local/printd/printd /data/local/printd/start.sh'"

# 看打印机认没认出来（应该打印出 printer: 04a9:176c ... iface=1 ep_out=0x01）
adb shell "/system/xbin/subin -c '/data/local/printd/printd -l'"

# 起服务
adb shell "sh /data/local/printd/start.sh"
adb shell "ps | grep printd | grep -v grep; netstat -ltn | grep 9100"
```

## 开机自启

Android 上最省事的钩子是 `/system/etc/install-recovery.sh`（init 以 root 执行它）：

```bash
/system/xbin/subin -c 'mount -o rw,remount /system'
# 备份原件（只备份一次，卸载时用它还原）
adb shell "/system/xbin/subin -c 'cp /system/etc/install-recovery.sh /data/local/tmp/install-recovery.orig.sh'"
# 末尾追加两行
# PRINTD_BOOT_HOOK: USB 打印机 -> TCP 9100
# /data/local/printd/start.sh
/system/xbin/subin -c 'chmod 755 /system/etc/install-recovery.sh; sync'
/system/xbin/subin -c 'mount -o ro,remount /system'
```

两个必踩的坑：

- `printf ... >> /system/etc/install-recovery.sh` 追加会**静默失败**（文件不变、没报错）。本地拼好整份内容再 `cp -f` 覆盖才生效。
- 改完的文件**必须有执行位**（`chmod 755`）。init 是用 `execve` 直接跑这个脚本的，`644` 会 EACCES **静默退出**，症状就是"重启后服务没起来、日志里连一行都没有"。

`device/start.sh` 自带幂等判断（已在跑就退出），所以被重复调用没关系。

## Windows 侧准备

1. 装佳能官方驱动。MG2400 的驱动在佳能中国支持页：
   `https://www.canon.com.cn/supports/download/simsdetail/0100533211.html`
   页面上的下载链接藏在隐藏域里，取直链下载，得到一个自解压 exe（约 20 MB）。
2. 这个 exe **不能用 `extrac32` 解**（不是 cab）。跑起来等 10 秒，去 `%TEMP%` 里捡它解压出来的目录，里面就有 `Driver\MG2400P6.inf`（64 位）/ `MG2400P3.inf`（32 位），然后可以杀掉安装向导。
3. 装驱动 + 建端口 + 建打印机：见 `scripts/windows-setup.ps1`（用 WMI 建 raw 端口，因为 `Add-PrinterPort` 的 `-SNMP` 是 `uint` 不是 bool，参数很容易报“值无效”）。

手工等价命令（管理员）：

```powershell
# 端口（WMI，最稳）
$t = ([wmiclass]'root/cimv2:Win32_TCPIPPrinterPort').CreateInstance()
$t.Name='IP_192.168.10.21'; $t.HostAddress='192.168.10.21'; $t.PortNumber=9100
$t.Protocol=1; $t.SNMPEnabled=$false; $t.Put()

# 驱动 + 打印机
pnputil /add-driver "C:\Temp\mg2400\Driver\MG2400P6.inf" /install
Add-PrinterDriver -Name "Canon MG2400 series Printer"
Add-Printer -Name "Canon MG2400 (DM1016)" -DriverName "Canon MG2400 series Printer" -PortName "IP_192.168.10.21"
```

## 验证

```powershell
Test-NetConnection 192.168.10.21 -Port 9100     # 通不通
$p = Get-CimInstance Win32_Printer -Filter "Name='Canon MG2400 (DM1016)'"
Invoke-CimMethod -InputObject $p -MethodName PrintTestPage   # 0 = 已提交
```

盒子侧日志（每份任务一行，字节数要和电脑侧假脱机大小对得上）：

```
[2026-12-09 14:20:08] connection from 192.168.10.19:65041
[2026-12-09 14:20:09] job start: /dev/bus/usb/003/002 from 192.168.10.19 iface=1 ep_out=0x01 ep_in=0x82 (04a9:176c)
[2026-12-09 14:20:11] job done: 15271 bytes, rc=0, 1.9s
```

`rc=0` 且字节数和 `Get-PrintJob` 里的大小一致，就说明数据完整写进打印机了。末尾的耗时是 1.1.0 新增的，用来和电脑侧假脱机时长对照。

只连上、没发数据的情况现在会单独记一行，**不再冒充成功作业**：

```
[2026-12-09 14:19:35] connection from 192.168.10.19:65027
[2026-12-09 14:19:35] empty connection from 192.168.10.19 (closed without data)
[2026-12-09 14:19:36] connection from 192.168.10.19:65028
[2026-12-09 14:19:51] empty connection from 192.168.10.19 (no data in 15s, dropped)
```

> 注意：开机自启那一行的时间戳可能是 `1970-01-01 xx:xx:xx` —— 这个 ROM 联网对时之前系统时间是 1970，属正常现象，不代表没启动。

本机实测记录：冷启动后 `printd` 自动以 root 拉起（PPID 1），电脑侧 `9100` 直接可连；随后从电脑提交一份 11606 字节的文本任务，盒子日志 `job done: 11606 bytes, rc=0`，正常出纸。

纸上没东西就是打印机自己的事（墨盒/缺纸/报错灯），不是传输链路的问题。

## 排障

| 现象 | 原因 / 处理 |
|---|---|
| `printd -l` 什么都没输出 | 打印机没被识别：换线、换供电、确认开机；`ls /sys/bus/usb/devices` 看有没有新设备 |
| `CLAIMINTERFACE` 返回 `EBUSY` | 该接口被别的驱动占了（U 盘是 `usb_storage`）。拔掉 U 盘即可；本方案与 U 盘不能共用唯一那个口 |
| 日志里 `empty connection from x.x.x.x (closed without data)` | 电脑侧只建了连接没发数据（端口测试、或 Windows 假脱机把作业渲染成 0 字节）。**这是客户端的问题，不是服务挂了**，不会占用打印机 |
| 日志里 `idle 60s, job aborted at N bytes` | 传了一半客户端断流（拔网线/睡眠/驱动崩），服务已主动放弃这次作业并释放打印机，下一台电脑可以立刻打印 |
| 电脑侧报“打印机脱机 / 无法打印” | 先 `Test-NetConnection`；再看 `ps | grep printd` 是否还活着，挂了就 `sh /data/local/printd/start.sh` |
| 打一半卡住 | 打印机缓冲区/线材问题；日志里 `rc=` 非 0 会打错误码，重新插拔 USB 后会自动重新扫设备 |
| 重启后不自动起 | 1) `/system/etc/install-recovery.sh` 的**权限必须是 755**（644 时 init 执行失败且完全不留日志）；2) 末尾要有 `PRINTD_BOOT_HOOK` 两行；3) `/data/local/printd/start.sh` 可执行 |
| 重启后 9100 不监听，日志末行是 `no printer-class USB device found (vid=0000 pid=0000)` | 开机时打印机比盒子晚枚举，`printd` 首次扫描落空就退出了。`device/watch.sh` 会自动每 5 秒重试，正常一会儿就自己起来；急用可 `sh /data/local/printd/start.sh` 立刻拉一把 |
| `adb shell` 起的进程一退出就没 | 必须 `setsid ... </dev/null &`；不要用 `su -c '... &'` 起后台进程（会被连带杀掉） |

## 更新日志

### v1.1.0（2026-12-09，实机踩坑后的修复版）

1. **0 字节连接不再冒充成功作业。** 以前客户端连上就把 socket 关掉，`recv` 返回 0，循环直接 break，日志照样写 `job done: 0 bytes` —— 看起来"打印成功但没纸"，其实打印机一个字节都没收到。现在这种情况记 `empty connection ... (closed without data)`，而且**不再提前 claim USB 接口**：先确认真收到数据，才去占用打印机。
2. **600 秒超时拆成两段。** 连接后 15 秒内没收到第一个字节就丢弃（挡住端口探测和半开连接）；传输中 60 秒没有新数据判定作业中断，`rc=-2` 并释放打印机。旧版是单线程 + 600 秒一刀切 —— 任何一台机器连上不发数据，就能把打印服务占住 10 分钟，后面所有电脑排队，表现出来就是"突然不能打印了"。
3. **修掉看护脚本里一个致命匹配 bug。** 这台盒子的 `ps` 只显示进程名、**不显示命令行参数**，而 `watch.sh` 用 `ps | grep "$DIR/printd -p"` 判断存活，永远匹配不到 → 每 5 秒拉起一个新的 printd，第一个占了端口，后面的全部 `bind 9100: Address in use` 秒退。日志被刷到 2.2 MB / 3.4 万行，真正的原因全被淹没。现在改成**判断端口是否在监听 + `watch.pid` 单实例保护**，`start.sh` 同样改为端口判断，日志轮转里的 `mv` 也换成 `cp` + 清空（这台盒子上同目录 `mv` 会报 `Cross-device link`）。

升级就是覆盖二进制和两个脚本后重启服务：

```bash
adb push bin/printd /data/local/tmp/printd_new
adb push device/watch.sh /data/local/tmp/watch.sh.new
adb push device/start.sh /data/local/tmp/start.sh.new
# 杀掉旧 printd / watch.sh 后 cp 到位、chmod 755、sh /data/local/printd/start.sh
```

实机验证记录（DM1016 + MG2400）：空连接 → `empty connection (closed without data)`；连上不发数据 → 15 秒整 `no data in 15s, dropped`；真实打印 → `job done: 15271 bytes, rc=0, 1.9s` 正常出纸；`adb reboot` 冷启动后自动起来并再次打印成功。

## 已知限制

- **本仓库只做打印**：扫描走另一个接口、另一套协议，见 `dm1016-scan-server`。
- **独占唯一 USB 口**：插打印机就不能插 U 盘。要共存得用带独立供电的 USB HUB，且 Android 4.4 对 HUB 多设备枚举不太稳，自己试。
- **没有双向状态回传**：纸张尺寸、墨量、错误状态都在电脑侧驱动里算；盒子上看到的是“字节写完了没有”。
- 端口是明文 raw，**只适合局域网**，别往公网映射。
- **单线程、一次只服务一台电脑**：有人正在传数据时，第二台电脑连上会排队等第一份结束（正常打印几秒到几十秒，能接受）。真要多机并发得改成每连接一个线程，但 Android 4.4 上 USB 接口本身也只能被一个进程 claim，收益不大。
- **看护脚本不能用 `ps` 的参数匹配**：这个 ROM 的 `ps` 只输出进程名，`ps | grep "printd -p"` 永远为空。二次开发时一律用端口或 pidfile 判断存活。

## 目录结构

```
bin/printd            预编译 ARM 静态二进制（armv7, musl, 无动态依赖）
bin/usbprobe          USB 调试小工具（看接口/端点/发 SCSI INQUIRY）
device/start.sh       启动器（幂等 + 日志轮转），开机钩子调它，内部拉起 watch.sh；用端口判断是否已在跑
device/watch.sh       看护进程：端口不在监听就每 5 秒重试（解决开机枚举时序），pid 写 watch.pid
scripts/vm-install.ps1    推到盒子 + 挂开机自启
scripts/windows-setup.ps1 电脑侧建端口/驱动/打印机
scripts/uninstall.ps1     卸载（摘钩子、停服务）
src/printd.c          守护进程源码
src/usbprobe.c        usbfs 验证工具源码
build.sh              交叉编译（zig，不装 NDK）
```

## 自己编译

```bash
pip install ziglang          # 或系统装 zig
./build.sh                   # 产出 bin/printd、bin/usbprobe
```

用的是 `zig cc -target arm-linux-musleabihf -mcpu=generic+v7a -static`：产物约 50 KB，静态链接，Android 4.4 上直接可跑，不用管 NDK 和 glibc 版本。

换成别的打印机：改 `-v`/`-d` 或直接 `printd -l` 看识别结果，一般不用改代码（只要它有一个 class 07 的接口和一个 bulk OUT 端点）。

## 卸载

```powershell
.\scripts\uninstall.ps1 -Device 192.168.10.21:5555 -RemoveData
```

## License

MIT






