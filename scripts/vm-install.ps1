<#
  在盒子上装 printd（USB 打印机 -> TCP 9100 网络打印服务）
  用法：
    .\vm-install.ps1 -Device 192.168.10.21:5555 -Adb C:\platform-tools\adb.exe
  可选：
    -Root /system/xbin/subin   盒子上真正能拿到 root 的入口（不同 ROM 不一样）
    -Port 9100                 监听端口
    -SkipBootHook              不写开机自启，只手动起一次
#>
param(
  [string]$Device = '192.168.10.21:5555',
  [string]$Adb = 'adb',
  [string]$Root = '/system/xbin/subin',
  [int]$Port = 9100,
  [switch]$SkipBootHook
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $PSScriptRoot

function Sh([string]$cmd) { & $Adb -s $Device shell $cmd }
function AsRoot([string]$cmd) { & $Adb -s $Device shell "$Root -c '$cmd'" }

Write-Host "== 检查设备" -ForegroundColor Cyan
$state = & $Adb -s $Device get-state 2>&1
if ($state -notmatch 'device') { throw "设备不可用：$state（先 adb connect $Device）" }
$abi = Sh "getprop ro.product.cpu.abi"
Write-Host "   ABI = $abi"

Write-Host "== 推送二进制" -ForegroundColor Cyan
& $Adb -s $Device push "$here\bin\printd" /data/local/tmp/printd | Out-Null
& $Adb -s $Device push "$here\device\start.sh" /data/local/tmp/printd-start.sh | Out-Null
AsRoot "mkdir -p /data/local/printd; cp -f /data/local/tmp/printd /data/local/printd/printd; cp -f /data/local/tmp/printd-start.sh /data/local/printd/start.sh; chmod 755 /data/local/printd/printd /data/local/printd/start.sh"

Write-Host "== 探测打印机" -ForegroundColor Cyan
$list = AsRoot "/data/local/printd/printd -l"
Write-Host $list
if ($list -notmatch 'printer:') { throw "没找到打印类 USB 设备，检查线/电源/口" }

if (-not $SkipBootHook) {
  Write-Host "== 挂开机自启（install-recovery.sh）" -ForegroundColor Cyan
  AsRoot "mount -o rw,remount /system"
  $tmp = Join-Path $env:TEMP 'install-recovery.sh'
  & $Adb -s $Device pull /system/etc/install-recovery.sh $tmp | Out-Null
  if (-not (Test-Path "$tmp.orig")) { Copy-Item $tmp "$tmp.orig" }
  $orig = [IO.File]::ReadAllText($tmp)
  if ($orig -notmatch 'PRINTD_BOOT_HOOK') {
    $new = $orig.TrimEnd() + "`n# PRINTD_BOOT_HOOK: USB 打印机 -> TCP $Port`n/data/local/printd/start.sh`n"
    $push = Join-Path $env:TEMP 'ir-new.sh'
    [IO.File]::WriteAllText($push, $new, (New-Object System.Text.UTF8Encoding($false)))
    & $Adb -s $Device push $push /data/local/tmp/ir-new.sh | Out-Null
    AsRoot "cp -f /data/local/tmp/ir-new.sh /system/etc/install-recovery.sh; sync"
  }
  # 一定要有执行位：init 用 execve 跑它，644 会 EACCES 静默失败
  AsRoot "chmod 755 /system/etc/install-recovery.sh; sync"
  AsRoot "ls -l /system/etc/install-recovery.sh"
  AsRoot "mount -o ro,remount /system"
}

Write-Host "== 启动服务" -ForegroundColor Cyan
Sh "sh /data/local/printd/start.sh"
Start-Sleep -Seconds 2
$ps = Sh "ps | grep printd | grep -v grep"
Write-Host $ps
if ($ps -notmatch 'printd') { throw "没起来，看 /data/local/printd/printd.log" }

Write-Host "== 端口连通性" -ForegroundColor Cyan
$ok = Test-NetConnection -ComputerName ($Device -split ':')[0] -Port $Port -InformationLevel Quiet
Write-Host "   $($Device -split ':')[0]:$Port -> $ok"
if ($ok) { Write-Host "`n装好了。电脑上跑 scripts\windows-setup.ps1 建端口+打印机。" -ForegroundColor Green }

